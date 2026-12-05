#include "armor/NeighborGrid.h"

#include <algorithm>
#include <cmath>

namespace armor {

namespace {

std::uint32_t hashCell(std::int32_t cx, std::int32_t cy) {
    // Multiply by large primes and mix - spreads neighbouring cells over the table.
    return (static_cast<std::uint32_t>(cx) * 73856093u) ^ (static_cast<std::uint32_t>(cy) * 19349663u);
}

std::size_t nextPowerOfTwo(std::size_t v) {
    std::size_t p = 1;
    while (p < v) {
        p <<= 1;
    }
    return p;
}

} // namespace

void NeighborGrid::build(std::span<const Vec2> positions, double radius, ThreadPool& pool) {
    const std::size_t n = positions.size();
    const double invCell = 1.0 / radius;
    const double r2 = radius * radius;
    const std::size_t tableSize = nextPowerOfTwo(std::max<std::size_t>(64, 2 * n));
    const std::uint32_t mask = static_cast<std::uint32_t>(tableSize - 1);

    cellX_.resize(n);
    cellY_.resize(n);
    bucketOf_.resize(n);
    pool.parallelFor(n, [&](std::size_t b, std::size_t e) {
        for (std::size_t i = b; i < e; ++i) {
            cellX_[i] = static_cast<std::int32_t>(std::floor(positions[i].x * invCell));
            cellY_[i] = static_cast<std::int32_t>(std::floor(positions[i].y * invCell));
        }
    });
    if (n == 0) { start_.assign(1, 0); list_.clear(); return; }

    // DENSE GRID (the usual case): the particles' cells span a compact box, so cell (x, y) has its own slot -
    // no hash collisions to filter out. Each cell lists its particles in index order, exactly like the hashed
    // buckets after filtering, so the neighbour lists (and every sum over them) come out identical.
    // Far-flung debris that would make the box huge falls back to the hash table below.
    std::int32_t x0 = cellX_[0], x1 = x0, y0 = cellY_[0], y1 = y0;
    for (std::size_t i = 1; i < n; ++i) {
        x0 = std::min(x0, cellX_[i]); x1 = std::max(x1, cellX_[i]);
        y0 = std::min(y0, cellY_[i]); y1 = std::max(y1, cellY_[i]);
    }
    const std::int64_t nx = std::int64_t{x1} - x0 + 1, ny = std::int64_t{y1} - y0 + 1;
    if (nx * ny <= std::max<std::int64_t>(4 * static_cast<std::int64_t>(n), 4096)) {
        buildDense(positions, r2, x0, y0, static_cast<std::int32_t>(nx), static_cast<std::int32_t>(ny), pool);
        return;
    }
    pool.parallelFor(n, [&](std::size_t b, std::size_t e) {
        for (std::size_t i = b; i < e; ++i) bucketOf_[i] = hashCell(cellX_[i], cellY_[i]) & mask;
    });

    // Counting sort by bucket (stable: keeps particle index order inside a bucket).
    bucketStart_.assign(tableSize + 1, 0);
    for (std::size_t i = 0; i < n; ++i) {
        ++bucketStart_[bucketOf_[i] + 1];
    }
    for (std::size_t b = 0; b < tableSize; ++b) {
        bucketStart_[b + 1] += bucketStart_[b];
    }
    sorted_.resize(n);
    count_.assign(tableSize, 0);
    for (std::size_t i = 0; i < n; ++i) {
        const std::uint32_t b = bucketOf_[i];
        sorted_[bucketStart_[b] + count_[b]++] = static_cast<std::uint32_t>(i);
    }

    // Visit the 3x3 cells around particle i and call f(j) for each neighbour.
    auto forEachNeighbor = [&](std::size_t i, auto&& f) {
        const std::int32_t cx = cellX_[i], cy = cellY_[i];
        for (std::int32_t dy = -1; dy <= 1; ++dy) {
            for (std::int32_t dx = -1; dx <= 1; ++dx) {
                const std::int32_t qx = cx + dx, qy = cy + dy;
                const std::uint32_t b = hashCell(qx, qy) & mask;
                for (std::uint32_t k = bucketStart_[b]; k < bucketStart_[b + 1]; ++k) {
                    const std::uint32_t j = sorted_[k];
                    if (j == i || cellX_[j] != qx || cellY_[j] != qy) {
                        continue; // itself, or another cell sharing the bucket
                    }
                    if (lengthSquared(positions[i] - positions[j]) < r2) {
                        f(j);
                    }
                }
            }
        }
    };

    // Pass 1: search once, keeping up to kScratch neighbours per particle in a
    // scratch slab (the search was ~1/3 of each step and used to run twice).
    constexpr std::size_t kScratch = 48;
    start_.resize(n + 1);
    std::vector<std::uint32_t>& counts = count_;
    counts.assign(n, 0);
    scratch_.resize(n * kScratch);
    pool.parallelFor(n, [&](std::size_t b, std::size_t e) {
        for (std::size_t i = b; i < e; ++i) {
            std::uint32_t c = 0;
            std::uint32_t* out = scratch_.data() + i * kScratch;
            forEachNeighbor(i, [&](std::uint32_t j) {
                if (c < kScratch) out[c] = j;
                ++c;
            });
            counts[i] = c;
        }
    });
    start_[0] = 0;
    for (std::size_t i = 0; i < n; ++i) {
        start_[i + 1] = start_[i] + counts[i];
    }

    // Pass 2: copy into the compact list; only crowded particles search again.
    list_.resize(start_[n]);
    pool.parallelFor(n, [&](std::size_t b, std::size_t e) {
        for (std::size_t i = b; i < e; ++i) {
            std::size_t w = start_[i];
            if (counts[i] <= kScratch) {
                const std::uint32_t* in = scratch_.data() + i * kScratch;
                std::copy(in, in + counts[i], list_.begin() + static_cast<std::ptrdiff_t>(w));
            } else {
                forEachNeighbor(i, [&](std::uint32_t j) { list_[w++] = j; });
            }
        }
    });
}

void NeighborGrid::buildDense(std::span<const Vec2> positions, double r2, std::int32_t x0, std::int32_t y0,
                              std::int32_t nx, std::int32_t ny, ThreadPool& pool) {
    const std::size_t n = positions.size();
    const std::size_t cells = static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny);
    // Counting sort by cell (stable: index order inside a cell), with the sorted positions copied alongside so
    // the search below reads memory in order.
    bucketStart_.assign(cells + 1, 0);
    for (std::size_t i = 0; i < n; ++i) {
        bucketOf_[i] = static_cast<std::uint32_t>((cellY_[i] - y0) * nx + (cellX_[i] - x0));
        ++bucketStart_[bucketOf_[i] + 1];
    }
    for (std::size_t c = 0; c < cells; ++c) bucketStart_[c + 1] += bucketStart_[c];
    sorted_.resize(n);
    sortedPos_.resize(n);
    count_.assign(cells, 0);
    for (std::size_t i = 0; i < n; ++i) {
        const std::uint32_t c = bucketOf_[i];
        const std::uint32_t k = bucketStart_[c] + count_[c]++;
        sorted_[k] = static_cast<std::uint32_t>(i);
        sortedPos_[k] = positions[i];
    }

    // The 3x3 cells around particle i, in the same order as the hashed search (dy, then dx).
    auto forEachNeighbor = [&](std::size_t i, auto&& f) {
        const std::int32_t cx = cellX_[i] - x0, cy = cellY_[i] - y0;
        const Vec2 xi = positions[i];
        for (std::int32_t qy = cy - 1; qy <= cy + 1; ++qy) {
            if (qy < 0 || qy >= ny) continue;
            for (std::int32_t qx = cx - 1; qx <= cx + 1; ++qx) {
                if (qx < 0 || qx >= nx) continue;
                const std::size_t c = static_cast<std::size_t>(qy) * static_cast<std::size_t>(nx) + static_cast<std::size_t>(qx);
                for (std::uint32_t k = bucketStart_[c]; k < bucketStart_[c + 1]; ++k) {
                    const std::uint32_t j = sorted_[k];
                    if (j != i && lengthSquared(xi - sortedPos_[k]) < r2) f(j);
                }
            }
        }
    };

    constexpr std::size_t kScratch = 48;
    start_.resize(n + 1);
    std::vector<std::uint32_t> counts(n);
    scratch_.resize(n * kScratch);
    pool.parallelFor(n, [&](std::size_t b, std::size_t e) {
        for (std::size_t i = b; i < e; ++i) {
            std::uint32_t c = 0;
            std::uint32_t* out = scratch_.data() + i * kScratch;
            forEachNeighbor(i, [&](std::uint32_t j) {
                if (c < kScratch) out[c] = j;
                ++c;
            });
            counts[i] = c;
        }
    });
    start_[0] = 0;
    for (std::size_t i = 0; i < n; ++i) start_[i + 1] = start_[i] + counts[i];
    list_.resize(start_[n]);
    pool.parallelFor(n, [&](std::size_t b, std::size_t e) {
        for (std::size_t i = b; i < e; ++i) {
            std::size_t w = start_[i];
            if (counts[i] <= kScratch) {
                const std::uint32_t* in = scratch_.data() + i * kScratch;
                std::copy(in, in + counts[i], list_.begin() + static_cast<std::ptrdiff_t>(w));
            } else {
                forEachNeighbor(i, [&](std::uint32_t j) { list_[w++] = j; });
            }
        }
    });
}

} // namespace armor
