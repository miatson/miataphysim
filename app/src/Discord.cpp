// Kept apart from raylib: windows.h clashes with raylib names (CloseWindow, Rectangle...).
#include "Discord.h"
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace {
// Application ID of the "MiataPhySim" app in the Discord Developer Portal (public, not a secret).
constexpr const char* kAppId = "1577970656421744761";
// Icon by web address (the repo's own file): the Discord client resolves portal asset
// names from a list it rarely refreshes, but takes a URL directly.
constexpr const char* kIconUrl = "https://raw.githubusercontent.com/miatson/miataphysim/main/app/resources/icon.png";
constexpr double kRetrySeconds = 15.0;  // look for Discord again this often
constexpr double kMinSendSeconds = 5.0; // Discord allows ~5 updates per 20 s

double nowSeconds() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

// Discord wants 2..128 characters per line.
std::string fitLine(std::string s) {
    if (s.size() > 128) s = s.substr(0, 125) + "...";
    while (s.size() < 2) s += ' ';
    return s;
}
} // namespace

std::string discordJsonEscape(const std::string& s) {
    std::string out;
    for (const unsigned char c : s) {
        if (c == '"' || c == '\\') { out += '\\'; out += static_cast<char>(c); }
        else if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); out += b; }
        else out += static_cast<char>(c);
    }
    return out;
}

DiscordPresence::DiscordPresence() : pipe_(INVALID_HANDLE_VALUE) {
    assert(discordJsonEscape("a\"b\\c\n") == "a\\\"b\\\\c\\u000a");
    startUnix_ = std::chrono::duration_cast<std::chrono::seconds>(
                     std::chrono::system_clock::now().time_since_epoch()).count();
}

DiscordPresence::~DiscordPresence() { disconnect(); }

bool DiscordPresence::connect() {
    for (int i = 0; i < 10 && pipe_ == INVALID_HANDLE_VALUE; ++i) {
        const std::string name = "\\\\.\\pipe\\discord-ipc-" + std::to_string(i);
        HANDLE h = CreateFileA(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE) pipe_ = h;
    }
    if (pipe_ == INVALID_HANDLE_VALUE) return false;
    if (!send(0, std::string("{\"v\":1,\"client_id\":\"") + kAppId + "\"}")) return false;
    sent_.clear(); // a new connection has no activity yet
    ready_ = false;
    return true;
}

void DiscordPresence::disconnect() {
    if (pipe_ != INVALID_HANDLE_VALUE) CloseHandle(pipe_); // Discord clears the activity on close
    pipe_ = INVALID_HANDLE_VALUE;
    sent_.clear();
    ready_ = false;
}

bool DiscordPresence::send(int opcode, const std::string& json) {
    std::vector<char> frame(8 + json.size());
    const std::int32_t header[2] = {opcode, static_cast<std::int32_t>(json.size())};
    std::memcpy(frame.data(), header, 8); // little-endian on Windows
    std::memcpy(frame.data() + 8, json.data(), json.size());
    DWORD written = 0;
    if (!WriteFile(pipe_, frame.data(), static_cast<DWORD>(frame.size()), &written, nullptr) || written != frame.size()) {
        disconnect();
        return false;
    }
    return true;
}

// Throw away Discord's replies so the pipe never fills up. The first reply is
// READY: activity sent before it is silently dropped.
void DiscordPresence::drain() {
    char buf[4096];
    DWORD avail = 0, got = 0;
    while (pipe_ != INVALID_HANDLE_VALUE) {
        if (!PeekNamedPipe(pipe_, nullptr, 0, nullptr, &avail, nullptr)) { disconnect(); return; } // Discord closed it
        if (avail == 0) return;
        if (!ReadFile(pipe_, buf, avail < sizeof buf ? avail : sizeof buf, &got, nullptr)) { disconnect(); return; }
        ready_ = true;
    }
}

void DiscordPresence::update(bool enabled, const std::string& details, const std::string& state) {
    if (!enabled) {
        disconnect();
        return;
    }
    const double now = nowSeconds();
    if (pipe_ == INVALID_HANDLE_VALUE) {
        if (now - lastTry_ < kRetrySeconds) return;
        lastTry_ = now;
        if (!connect()) return;
    }
    drain();
    const std::string key = details + '\n' + state;
    if (pipe_ == INVALID_HANDLE_VALUE || !ready_ || key == sent_ || now - lastSend_ < kMinSendSeconds) return;
    const std::string json =
        "{\"cmd\":\"SET_ACTIVITY\",\"nonce\":\"" + std::to_string(++nonce_) + "\",\"args\":{\"pid\":" +
        std::to_string(GetCurrentProcessId()) + ",\"activity\":{\"details\":\"" + discordJsonEscape(fitLine(details)) +
        "\",\"state\":\"" + discordJsonEscape(fitLine(state)) + "\",\"timestamps\":{\"start\":" +
        std::to_string(startUnix_) + "},\"assets\":{\"large_image\":\"" + kIconUrl + "\",\"large_text\":\"MiataPhySim\"}}}}";
    if (send(1, json)) {
        sent_ = key;
        lastSend_ = now;
    }
}
