#include "armor/Material.h"

#include <algorithm>
#include <utility>

namespace armor {

Material Material::fromYoungPoisson(std::string name, double density, double youngs, double poisson,
                                    std::string source) {
    Material m;
    m.name = std::move(name);
    m.source = std::move(source);
    m.density0 = density;
    m.bulkModulus = youngs / (3.0 * (1.0 - 2.0 * poisson));
    m.shearModulus = youngs / (2.0 * (1.0 + poisson));
    return m;
}

namespace {

// Keep 1 − sη away from zero: at η = 1/s the Hugoniot pressure is infinite
// (a material can't be compressed beyond a limiting density). Real impacts
// stay far below this; the clamp only protects against numerical blow-ups.
double clampCompression(double eta, double s) { return std::min(eta, 0.9 / s); }

} // namespace

double Material::pressure(double density, double energy) const {
    if (const auto* pe = std::get_if<PolynomialEos>(&eos)) {
        const double mu = density / density0 - 1.0;
        return mu > 0.0 ? mu * (pe->K1 + mu * (pe->K2 + mu * pe->K3)) : pe->K1 * mu;
    }
    if (const auto* jwl = std::get_if<JwlEos>(&eos)) { // detonation products
        const double V = density0 / density;
        const double E = density0 * energy;
        return jwl->A * (1.0 - jwl->omega / (jwl->R1 * V)) * std::exp(-jwl->R1 * V) +
               jwl->B * (1.0 - jwl->omega / (jwl->R2 * V)) * std::exp(-jwl->R2 * V) + jwl->omega * E / V;
    }
    if (const auto* mg = std::get_if<MieGruneisenEos>(&eos)) {
        const double rho0c2 = density0 * mg->c0 * mg->c0;
        const double eta = 1.0 - density0 / density;
        if (eta <= 0.0) {
            // Tension / expansion: linear part only, capped at the Us-up fit's
            // cohesive limit rho0 c0^2 / (4 s) (eta grows without bound as the
            // material stretches; a torn rubber particle once pulled at -300 GPa).
            return rho0c2 * std::max(eta, -0.25 / mg->s) + mg->gamma0 * density0 * energy;
        }
        const double e = clampCompression(eta, mg->s);
        const double denom = 1.0 - mg->s * e;
        const double pH = rho0c2 * e / (denom * denom);
        const double eH = pH * e / (2.0 * density0);
        return pH + mg->gamma0 * density0 * (energy - eH);
    }
    return bulkModulus * (density / density0 - 1.0);
}

// c² = ∂p/∂ρ at constant entropy = ∂p/∂ρ|_e + (p/ρ²) ∂p/∂e|_ρ
double Material::bulkSoundSpeed(double density, double energy) const {
    if (std::get_if<JwlEos>(&eos)) {
        // c^2 = dp/drho|e + (p/rho^2) dp/de|rho, with dp/de|rho = omega * rho for JWL.
        const double d = 1e-4 * density;
        const double dpdrho = (pressure(density + d, energy) - pressure(density - d, energy)) / (2.0 * d);
        const double omega = std::get<JwlEos>(eos).omega;
        const double c2 = dpdrho + std::max(pressure(density, energy), 0.0) / (density * density) * omega * density;
        const double unreacted = explosive ? std::sqrt(explosive->unreactedBulk / density0) : 0.0;
        return std::max(std::sqrt(std::max(c2, 0.0)), unreacted);
    }
    if (const auto* pe = std::get_if<PolynomialEos>(&eos)) {
        const double mu = std::max(density / density0 - 1.0, 0.0);
        const double dp = pe->K1 + mu * (2.0 * pe->K2 + 3.0 * mu * pe->K3); // dp/dμ
        return std::sqrt(std::max(dp, pe->K1) / density0);
    }
    if (const auto* mg = std::get_if<MieGruneisenEos>(&eos)) {
        const double rho0c2 = density0 * mg->c0 * mg->c0;
        const double eta = 1.0 - density0 / density;
        if (eta <= 0.0) {
            // Expanded material: keep the reference sound speed (no weaker than
            // that - it's only used for the time step and viscosity).
            return mg->c0;
        }
        const double e = clampCompression(eta, mg->s);
        const double denom = 1.0 - mg->s * e;
        const double pH = rho0c2 * e / (denom * denom);
        const double dpH = rho0c2 * (1.0 + mg->s * e) / (denom * denom * denom); // dp_H/dη
        const double deH = (dpH * e + pH) / (2.0 * density0);                     // de_H/dη
        const double gr = mg->gamma0 * density0;                                  // ∂p/∂e
        const double p = pH + gr * (energy - pH * e / (2.0 * density0));
        const double dEtaDrho = density0 / (density * density);
        const double c2 = (dpH - gr * deH) * dEtaDrho + p * gr / (density * density);
        return std::sqrt(std::max(c2, mg->c0 * mg->c0));
    }
    return std::sqrt(bulkModulus / density);
}

// -----------------------------------------------------------------------------
// Material library. Room-temperature data from the open literature; heats
// and tempers of real alloys vary, so treat these as representative.
//
// Mie-Grüneisen constants: Steinberg, "Equation of state and strength
// properties of selected materials", LLNL UCRL-MA-106439 (1996), and
// LASL Shock Hugoniot Data (Marsh, 1980).
// Johnson-Cook constants: Johnson & Cook (1983, 1985) unless noted.
// -----------------------------------------------------------------------------
std::vector<Material> defaultMaterials() {
    std::vector<Material> list;

    {
        Material m;
        m.name = "Steel (RHA / 4340-class)";
        m.key = "steel_rha";
        m.source = "4340 steel, Rc 30: JC from Johnson & Cook 1985; EOS Steinberg 1996. "
                   "RHA (MIL-DTL-12560) is a similar Ni-Cr-Mo steel.";
        m.density0 = 7850.0;
        m.eos = MieGruneisenEos{4578.0, 1.33, 1.67};
        m.bulkModulus = m.density0 * 4578.0 * 4578.0;
        m.shearModulus = 80.2e9;
        m.specificHeat = 477.0;
        m.strength = JohnsonCookStrength{792e6, 510e6, 0.26, 0.014, 1.03, 1793.0};
        m.failure = JohnsonCookFailure{0.05, 3.44, -2.12, 0.002, 0.61};
        m.spallStrength = 3.0e9;
        m.source += " Fracture: JC 1985 (4340); spall 3 GPa (steels: ~1.6-3.5 GPa in plate impact; no 4340 value found).";
        list.push_back(m);
    }
    {
        Material m;
        m.name = "Aluminium 6061-T6";
        m.key = "aluminium_6061";
        m.source = "JC: Lesuer et al., LLNL 2001; EOS Steinberg 1996.";
        m.density0 = 2703.0;
        m.eos = MieGruneisenEos{5240.0, 1.40, 1.97};
        m.bulkModulus = m.density0 * 5240.0 * 5240.0;
        m.shearModulus = 27.6e9;
        m.specificHeat = 896.0;
        m.strength = JohnsonCookStrength{324e6, 114e6, 0.42, 0.002, 1.34, 925.0};
        m.failure = JohnsonCookFailure{-0.77, 1.45, -0.47, 0.0, 1.6};
        m.spallStrength = 1.1e9;
        m.source += " Fracture: Lesuer 2000 (6061-T6); spall 1.1 GPa (plate-impact data 0.8-2.3 GPa).";
        list.push_back(m);
    }
    {
        Material m;
        m.name = "Copper (OFHC)";
        m.key = "copper_ofhc";
        m.source = "JC: Johnson & Cook 1983; EOS Steinberg 1996.";
        m.density0 = 8960.0;
        m.eos = MieGruneisenEos{3940.0, 1.49, 2.02};
        m.bulkModulus = m.density0 * 3940.0 * 3940.0;
        m.shearModulus = 46.0e9;
        m.specificHeat = 383.0;
        m.strength = JohnsonCookStrength{90e6, 292e6, 0.31, 0.025, 1.09, 1356.0};
        m.failure = JohnsonCookFailure{0.54, 4.89, -3.03, 0.014, 1.12};
        m.spallStrength = 1.3e9;
        m.source += " Fracture: JC 1985 (OFHC copper); spall 1.3 GPa (copper ~1.28 GPa, square pulse).";
        list.push_back(m);
    }
    {
        Material m;
        m.name = "Tungsten heavy alloy (93W-Ni-Fe)";
        m.key = "tungsten_wha";
        m.source = "JC: Johnson & Cook 1983 (tungsten alloy); EOS: Steinberg 1996 (90W alloy, "
                   "c0 4029 m/s, s 1.237).";
        m.density0 = 17600.0;
        m.eos = MieGruneisenEos{4029.0, 1.237, 1.54};
        m.bulkModulus = m.density0 * 4029.0 * 4029.0;
        m.shearModulus = 140.0e9;
        m.specificHeat = 134.0;
        m.strength = JohnsonCookStrength{1506e6, 177e6, 0.12, 0.016, 1.0, 1723.0};
        m.failure = JohnsonCookFailure{0.0, 0.33, -1.5, 0.0, 0.0};
        // Spall: plate-impact measurements on tungsten heavy alloys give 1.7-2.6 GPa
        // (was 3.5 GPa, ~75% high; changed 2026-11-28 - the long-rod validation
        // in the README was run with 3.5 GPa; little effect expected, the rod is
        // mostly in compression).
        m.spallStrength = 2.0e9;
        m.source += " Fracture: JC 1985 (tungsten alloy); spall 2.0 GPa (plate-impact data 1.7-2.6 GPa).";
        list.push_back(m);
    }
    {
        Material m;
        m.name = "Titanium Ti-6Al-4V";
        m.key = "titanium_6al4v";
        m.source = "JC: Lesuer, LLNL 2000; EOS Steinberg 1996.";
        m.density0 = 4430.0;
        m.eos = MieGruneisenEos{5130.0, 1.028, 1.23};
        m.bulkModulus = m.density0 * 5130.0 * 5130.0;
        m.shearModulus = 41.9e9;
        m.specificHeat = 580.0;
        m.strength = JohnsonCookStrength{1098e6, 1092e6, 0.93, 0.014, 1.1, 1878.0};
        m.failure = JohnsonCookFailure{-0.09, 0.25, -0.5, 0.014, 3.87};
        m.spallStrength = 4.0e9;
        m.source += " Fracture: Lesuer 2000 (Ti-6Al-4V); spall 4 GPa (plate-impact data 3.3-4.9 GPa).";
        list.push_back(m);
    }
    {
        // Structural steel used in the Borvik et al. perforation benchmarks.
        Material m;
        m.name = "Steel Weldox 460 E";
        m.key = "weldox_460e";
        m.source = "JC strength and fracture: Borvik, Hopperstad, Berstad, Langseth, Eur. J. Mech. A/Solids 20 "
                   "(2001); E 200 GPa, nu 0.33. EOS as for the RHA steel (Steinberg 1996). Spall ~3 GPa (approx.).";
        m.density0 = 7850.0;
        m.eos = MieGruneisenEos{4578.0, 1.33, 1.67};
        m.bulkModulus = m.density0 * 4578.0 * 4578.0;
        m.shearModulus = 75.2e9;
        m.specificHeat = 452.0;
        JohnsonCookStrength jc{490e6, 807e6, 0.73, 0.0114, 0.94, 1800.0};
        jc.refStrainRate = 5e-4; // the fit's reference rate
        m.strength = jc;
        JohnsonCookFailure jf{0.0705, 1.732, -0.54, -0.015, 0.0};
        jf.refStrainRate = 5e-4;
        m.failure = jf;
        m.spallStrength = 3.0e9;
        list.push_back(m);
    }
    {
        // Hardened projectile steel of the Borvik et al. tests: barely deforms.
        Material m;
        m.name = "Hardened tool steel (Arne, HRC 53)";
        m.key = "tool_steel_hrc53";
        m.source = "Borvik et al., Int. J. Impact Eng. 27 (2002): projectile modelled as bilinear elastic-plastic, "
                   "yield 1900 MPa, tangent modulus 15 GPa, E 204 GPa, nu 0.33. EOS as for the RHA steel. "
                   "No fracture model (the projectiles stayed intact).";
        m.density0 = 7850.0;
        m.eos = MieGruneisenEos{4578.0, 1.33, 1.67};
        m.bulkModulus = m.density0 * 4578.0 * 4578.0;
        m.shearModulus = 76.7e9;
        m.specificHeat = 452.0;
        m.strength = JohnsonCookStrength{1900e6, 15e9, 1.0, 0.0, 1.0, 1800.0};
        m.spallStrength = 4.0e9;
        list.push_back(m);
    }
    {
        // Ceramic armour: alumina 99.5% (Coors AD-995).
        Material m;
        m.name = "Alumina ceramic (AD-995)";
        m.key = "alumina_ad995";
        // The earlier set (rho 3700, G 90 GPa, HEL 2.79 GPa) is a much weaker,
        // lower-purity alumina: real AD-995 has HEL ~6.6 GPa. With it a ceramic
        // face did no better than aluminium of equal weight.
        m.source = "JH-2 for AD-995 (Zhang et al. 2019, Compos. Struct. 111258, Table 6): rho 3890, G 152 GPa, "
                   "K1/K2/K3 231/-160/2774 GPa, HEL 6.57 GPa, A 0.88, N 0.64, B 0.28, M 0.6, T 0.312 GPa, D1 0.01, "
                   "D2 0.7, beta 1. PHEL derived from these (test). C 0.007 (the paper prints 0.07; 0.007 is the usual "
                   "value and the cautious one). No fractured-strength cap is given, so none is used.";
        m.density0 = 3890.0;
        m.eos = PolynomialEos{231e9, -160e9, 2774e9};
        m.bulkModulus = 231e9;
        m.shearModulus = 152e9;
        m.specificHeat = 880.0;
        JohnsonHolmquist2 jh;
        jh.A = 0.88; jh.B = 0.28; jh.C = 0.007; jh.M = 0.6; jh.N = 0.64;
        jh.T = 0.312e9; jh.HEL = 6.57e9; jh.PHEL = 3.51e9; jh.sigmaHEL = 1.5 * (jh.HEL - jh.PHEL);
        jh.fracturedMax = 1e9; jh.D1 = 0.01; jh.D2 = 0.7; jh.beta = 1.0;
        m.strength = jh;
        list.push_back(m);
    }
    {
        // Ceramic armour: boron carbide, very hard and light.
        Material m;
        m.name = "Boron carbide ceramic (B4C)";
        m.key = "boron_carbide";
        m.source = "JH-2 (Johnson & Holmquist 1999, J. Appl. Phys. 85): A 0.927, B 0.7, C 0.005, M 0.85, N 0.67, "
                   "T 0.26 GPa, HEL 19 GPa, fractured cap 0.2, D1 0.001, D2 0.5, K1 233, K2 -593, K3 2800 GPa, "
                   "G 197 GPa, beta 1 (cross-checked: these give PHEL = 8.71 GPa, the published value).";
        m.density0 = 2510.0;
        m.eos = PolynomialEos{233e9, -593e9, 2800e9};
        m.bulkModulus = 233e9;
        m.shearModulus = 197e9;
        m.specificHeat = 950.0;
        JohnsonHolmquist2 jh;
        jh.A = 0.927; jh.B = 0.7; jh.C = 0.005; jh.M = 0.85; jh.N = 0.67;
        jh.T = 0.26e9; jh.HEL = 19e9; jh.PHEL = 8.71e9; jh.sigmaHEL = 1.5 * (19e9 - 8.71e9);
        jh.fracturedMax = 0.2; jh.D1 = 0.001; jh.D2 = 0.5; jh.beta = 1.0;
        m.strength = jh;
        list.push_back(m);
    }
    {
        // Ceramic armour: silicon carbide (SiC-B, Holmquist & Johnson).
        Material m;
        m.name = "Silicon carbide ceramic (SiC)";
        m.key = "silicon_carbide";
        m.source = "JH-2 SiC-B (Holmquist & Johnson): rho 3215, G 193 GPa, K1 220, K2 361, K3 0 GPa, HEL 11.7 GPa, "
                   "A 0.96, N 0.65, B 0.35, M 1.0, C 0.009 (two sources agree). PHEL 5.58 GPa derived from these "
                   "(uniaxial strain), so the set is self-consistent. Tensile strength 0.37 GPa, D1 = D2 = 0.48 and "
                   "rubble cap 0.8: single-source / approximate.";
        m.density0 = 3215.0;
        m.eos = PolynomialEos{220e9, 361e9, 0.0};
        m.bulkModulus = 220e9;
        m.shearModulus = 193e9;
        m.specificHeat = 750.0;
        JohnsonHolmquist2 jh;
        jh.A = 0.96; jh.B = 0.35; jh.C = 0.009; jh.M = 1.0; jh.N = 0.65;
        jh.T = 0.37e9; jh.HEL = 11.7e9; jh.PHEL = 5.58e9; jh.sigmaHEL = 1.5 * (11.7e9 - 5.58e9);
        jh.fracturedMax = 0.8; jh.D1 = 0.48; jh.D2 = 0.48; jh.beta = 1.0;
        m.strength = jh;
        list.push_back(m);
    }
    {
        // Rubber: the interlayer of NERA (steel-rubber-steel sandwiches) and of
        // many spaced arrays. Nearly incompressible but extremely soft in shear.
        Material m;
        m.name = "Rubber (neoprene)";
        m.key = "rubber_neoprene";
        // Shock data: Marsh, LASL Shock Hugoniot Data (1980), neoprene p.423:
        // rho0 1.439 g/cm3, five shots, Us 4.37-5.76 km/s at up 1.14-2.10 km/s.
        // Polymer Hugoniots curve: a straight line through those high-pressure
        // shots (c0 2.79 km/s) would make rubber ~5x too stiff at low pressure
        // (bulk modulus 11 GPa vs ~2 GPa) - exactly the range that drives NERA
        // bulging. So the line is ANCHORED at rubber's low-pressure bulk modulus
        // (~2 GPa -> c0 = 1.18 km/s) and its slope s = 2.4 keeps the five shots
        // within ~10% (Us at up 1.14/1.53/2.09: 3.91/4.86/6.20 vs 4.37/5.01/5.74).
        // Gruneisen 1.0, shear modulus 1 MPa, tensile strength 25 MPa,
        // elongation at break 700% (Fras 2021, NERA rubber 70 Shore A):
        // typical values, approximate.
        m.source = "EOS: c0 1.18 km/s (bulk modulus ~2 GPa) + slope 2.4 fitted to Marsh 1980 LASL neoprene shots "
                   "(within ~10% for up 1.1-2.1 km/s). Gruneisen 1.0, G 1 MPa, tensile 25 MPa, tear strain 2.1 "
                   "(700% elongation, Fras 2021): typical values, approx.";
        m.density0 = 1439.0;
        m.eos = MieGruneisenEos{1180.0, 2.4, 1.0};
        m.bulkModulus = m.density0 * 1180.0 * 1180.0;
        m.shearModulus = 1.0e6;
        m.specificHeat = 2170.0;
        m.strength = JohnsonCookStrength{25e6, 0.0, 1.0, 0.0, 1.0, 600.0};
        m.failure = JohnsonCookFailure{2.1, 0.0, 0.0, 0.0, 0.0};
        m.spallStrength = 25e6;
        list.push_back(m);
    }
    {
        // Solid polyurethane: filler / interlayer of composite armour (e.g. the
        // T-80U's ceramic-in-polyurethane inserts).
        Material m;
        m.name = "Polyurethane (solid)";
        m.key = "polyurethane";
        // Marsh 1980 LASL p.469: rho0 1.264 g/cm3, longitudinal 2.39 km/s,
        // shear 1.03 km/s -> bulk sound speed 2.07 km/s, G = rho cs^2 = 1.34 GPa.
        // Shots Us 3.64-9.76 km/s at up 0.66-5.08 km/s; line anchored at the
        // bulk sound speed with slope 1.55 (last shot within 4%, first 15% low).
        // Yield 60 MPa, tear strain 0.5, spall 60 MPa: typical values, approx.
        m.source = "EOS: Marsh 1980 LASL solid polyurethane (sound speeds 2.39/1.03 km/s -> c0 2.07 km/s, G 1.34 GPa), "
                   "slope 1.55 fitted to the shots. Yield 60 MPa, tear strain 0.5: typical values, approx.";
        m.density0 = 1264.0;
        m.eos = MieGruneisenEos{2070.0, 1.55, 1.0};
        m.bulkModulus = m.density0 * 2070.0 * 2070.0;
        m.shearModulus = 1.34e9;
        m.specificHeat = 1800.0;
        m.strength = JohnsonCookStrength{60e6, 0.0, 1.0, 0.0, 1.0, 550.0};
        m.failure = JohnsonCookFailure{0.5, 0.0, 0.0, 0.0, 0.0};
        m.spallStrength = 60e6;
        list.push_back(m);
    }
    {
        // A brittle penetrator grade: tungsten alloy Kennametal Y925 (92.5 % W,
        // Ni/Fe/Co), as fired at NERA in Fras 2021. Same strength and shock
        // behaviour as the tougher 93W grade above, but it stretches only 8 %
        // before breaking (vs ~20 % for the JC 1985 tungsten data), so its
        // Johnson-Cook fracture strains are scaled by 0.4.
        Material m = list[kTungstenHeavyAlloy];
        m.name = "Tungsten alloy, brittle grade (Y925)";
        m.key = "tungsten_y925";
        m.density0 = 17700.0;
        m.strength = JohnsonCookStrength{1258e6, 177e6, 0.12, 0.016, 1.0, 1723.0};
        m.failure = JohnsonCookFailure{0.0, 0.33 * 0.4, -1.5, 0.0, 0.0};
        m.source = "Fras 2021 (Materials 14, 3334): Y925, 17.7 g/cm3, yield 1258-1300 MPa, UTS 1350 MPa, elongation "
                   "8%. Hardening, rate and EOS as the 93W grade; JC fracture strains scaled by 0.4 (8% vs ~20%).";
        list.push_back(m);
    }
    {
        // Glass textolite / glass-fibre reinforced plastic: the filler of
        // Soviet hull arrays (e.g. T-80 glacis 50-35-50-35-50 steel/GRP).
        Material m;
        m.name = "Glass textolite (glass-fibre plastic)";
        m.key = "glass_textolite";
        // Marsh 1980 LASL p.438 "Polyester, fiber-glass reinforced (Doron)":
        // rho0 1.942 g/cm3, 14 shots up 0.89-4.16 km/s -> linear fit c0 2.574
        // km/s, s 1.375 (all shots within 7%). Shear modulus 4.5 GPa, yield
        // 250 MPa, brittle (fracture strain 0.05), spall 150 MPa: typical GRP
        // laminate values, approximate.
        m.source = "EOS: Marsh 1980 LASL fiber-glass reinforced polyester (Doron), fit c0 2.574 km/s, s 1.375 "
                   "(14 shots, within 7%). G 4.5 GPa, yield 250 MPa, fracture strain 0.05: typical values, approx.";
        m.density0 = 1942.0;
        m.eos = MieGruneisenEos{2574.0, 1.375, 1.0};
        m.bulkModulus = m.density0 * 2574.0 * 2574.0;
        m.shearModulus = 4.5e9;
        m.specificHeat = 1000.0;
        m.strength = JohnsonCookStrength{250e6, 0.0, 1.0, 0.0, 1.0, 600.0};
        m.failure = JohnsonCookFailure{0.05, 0.0, 0.0, 0.0, 0.0};
        m.spallStrength = 150e6;
        list.push_back(m);
    }
    // ---- High explosives (Stage G) -------------------------------------------
    // JWL constants: Dobratz & Crawford, LLNL Explosives Handbook (UCRL-52997
    // Chg. 2, 1985), as tabulated in Kipp, SAND2001-3846 Table A1 (Comp B, C-4)
    // and Dobratz 1972 (TNT). E0 checked by CJ consistency: the JWL pressure at
    // the CJ point (V_CJ = g/(g+1), g = rho0 D^2/P_CJ - 1, E = E0 + P_CJ (1 - V_CJ)/2)
    // equals P_CJ for E0 = 8.50 GPa (Comp B, published 8.5), 9.00 (C-4), 6.00 (TNT,
    // = 3.681 MJ/kg). Unburnt state and impact-initiation threshold: approximate.
    auto explosive = [&](const char* name, const char* key, double rho, double D, double pcj, JwlEos jwl,
                         double E0, double unreactedC0, double pInit, const char* src) {
        Material m;
        m.name = name;
        m.key = key;
        m.source = src;
        m.density0 = rho;
        m.eos = jwl;
        m.bulkModulus = rho * unreactedC0 * unreactedC0;
        m.shearModulus = 1.0e8; // a fluid in practice: no strength (yield 0 below)
        m.specificHeat = 1000.0;
        m.strength = JohnsonCookStrength{0.0, 0.0, 1.0, 0.0, 1.0, 1.0e9};
        m.explosive = Explosive{D, pcj, E0, m.bulkModulus, pInit};
        list.push_back(m);
    };
    explosive("TNT", "explosive_tnt", 1630.0, 6930.0, 21.0e9, JwlEos{373.8e9, 3.747e9, 4.15, 0.90, 0.35}, 6.00e9,
              2500.0, 6.0e9,
              "JWL: Dobratz 1972 (rho 1630, A 373.8 GPa, B 3.747 GPa, R1 4.15, R2 0.9, w 0.35, e0 3.681 MJ/kg); "
              "D 6930 m/s, P_CJ 21 GPa. Unburnt c0 2.5 km/s and 6 GPa impact-initiation threshold: approximate.");
    explosive("Composition B (RDX/TNT 64/36)", "explosive_comp_b", 1717.0, 7980.0, 29.5e9,
              JwlEos{524.2e9, 7.678e9, 4.20, 1.10, 0.34}, 8.50e9, 2700.0, 5.0e9,
              "JWL: Dobratz & Crawford 1985 via Kipp SAND2001-3846 Table A1 (rho 1717, D 7980 m/s, P_CJ 29.5 GPa, "
              "A 524.2 GPa, B 7.678 GPa, R1 4.2, R2 1.1, w 0.34); E0 8.5 GPa. Unburnt c0 2.7 km/s, 5 GPa threshold: approx.");
    explosive("C-4 (plastic explosive)", "explosive_c4", 1601.0, 8193.0, 28.0e9,
              JwlEos{609.77e9, 12.95e9, 4.50, 1.40, 0.25}, 9.00e9, 2600.0, 4.0e9,
              "JWL: Dobratz & Crawford 1985 via Kipp SAND2001-3846 Table A1 (rho 1601, D 8193 m/s, P_CJ 28 GPa, "
              "A 609.77 GPa, B 12.95 GPa, R1 4.5, R2 1.4, w 0.25); E0 9.0 GPa from CJ consistency. Unburnt c0 2.6 km/s, "
              "4 GPa threshold: approx. Also the stand-in for ERA explosive (Kontakt-5's 4S22 is not public).");
    {
        // Depleted uranium alloy of US long rods (M829 family) and Abrams HA armour.
        // Kept last so the indices above stay put. DU's edge over tungsten is
        // denser (18.6 vs 17.6) and much stronger heat softening (JC m 1.0, melt
        // 1473 K): it "self-sharpens" by shear banding instead of mushrooming.
        // shortcut: shear bands are thinner than a particle, so only the heat
        // softening part shows; a real band-forming model would need finer spacing.
        Material m;
        m.name = "Depleted uranium (U-0.75Ti)";
        m.key = "uranium_du";
        m.source = "JC strength: Johnson & Cook 1983, DU-.75Ti (A 1079 MPa, B 1120 MPa, n 0.25, C 0.007, m 1.0, "
                   "melt 1473 K, G 77.5 GPa, cp 117 J/kgK; as widely reproduced - not re-checked against the scan). "
                   "EOS: Steinberg 1996 uranium (c0 2487 m/s, s 2.2, gamma 2.03) at the alloy's 18.6 g/cc. Fracture: "
                   "tungsten-alloy form (no public JC fracture set for DU; similar ductility, ~20% elongation) - approx. "
                   "Spall ~3.5 GPa (plate-impact range for U-0.75Ti, approx.).";
        m.density0 = 18600.0;
        m.eos = MieGruneisenEos{2487.0, 2.2, 2.03};
        m.bulkModulus = m.density0 * 2487.0 * 2487.0;
        m.shearModulus = 77.5e9;
        m.specificHeat = 117.0;
        m.strength = JohnsonCookStrength{1079e6, 1120e6, 0.25, 0.007, 1.0, 1473.0};
        m.failure = JohnsonCookFailure{0.0, 0.33, -1.5, 0.0, 0.0};
        m.spallStrength = 3.5e9;
        list.push_back(m);
    }
    return list;
}

int findMaterial(std::span<const Material> materials, std::string_view name) {
    for (std::size_t i = 0; i < materials.size(); ++i) {
        if (materials[i].name == name || (!materials[i].key.empty() && materials[i].key == name)) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

} // namespace armor
