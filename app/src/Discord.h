#pragma once
#include <string>

// Discord Rich Presence over the Discord app's local pipe (no SDK). Shows
// "Playing MiataPhySim" with two lines of text on the user's profile. Does
// nothing when Discord isn't running; reconnects if Discord starts later.
class DiscordPresence {
public:
    DiscordPresence();
    ~DiscordPresence();
    DiscordPresence(const DiscordPresence&) = delete;
    DiscordPresence& operator=(const DiscordPresence&) = delete;

    // Call every frame; sends only when the text changed, at most every few seconds.
    void update(bool enabled, const std::string& details, const std::string& state);

private:
    bool connect();
    void disconnect();
    bool send(int opcode, const std::string& json);
    void drain();

    void* pipe_;
    long long startUnix_;
    double lastTry_ = -1e9, lastSend_ = -1e9;
    std::string sent_; // details + state last sent
    int nonce_ = 0;
    bool ready_ = false; // Discord answered the handshake
};

// JSON string escaping, exposed for the self-check in Discord.cpp.
std::string discordJsonEscape(const std::string& s);
