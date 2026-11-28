// websocket.h -- the client side of RFC 6455 (WebSocket), with no socket and no platform code in it.
//
// Jellyfin pushes SyncPlay commands to a client over its /socket WebSocket; this file is only the bytes:
// the opening handshake, frames out (masked, as a client must), and an incremental parser for the frames
// that come back. syncplay_net.cpp moves the bytes over a net::Conn; the host tests feed them in directly.
//
// Deliberately small: text messages, ping/pong, close, fragmentation. No extensions or compression (we
// never offer any, so a server may not use them), and a size cap so a bad server cannot fill the heap.
#pragma once
#include <cstdint>
#include <cstring>
#include <string>

namespace ws {

// ---- SHA-1 and base64: only for the handshake's Sec-WebSocket-Accept check ---------------------------------

inline std::string sha1(const std::string& data) {
    uint32_t h0 = 0x67452301u, h1 = 0xEFCDAB89u, h2 = 0x98BADCFEu, h3 = 0x10325476u, h4 = 0xC3D2E1F0u;
    std::string msg = data;
    msg.push_back((char)0x80);
    while (msg.size() % 64 != 56) msg.push_back('\0');
    const uint64_t bits = (uint64_t)data.size() * 8u;
    for (int i = 7; i >= 0; i--) msg.push_back((char)((bits >> (i * 8)) & 0xFF));

    auto rol = [](uint32_t v, int n) { return (v << n) | (v >> (32 - n)); };
    for (size_t chunk = 0; chunk < msg.size(); chunk += 64) {
        uint32_t w[80];
        for (int i = 0; i < 16; i++) {
            const unsigned char* p = (const unsigned char*)msg.data() + chunk + (size_t)i * 4;
            w[i] = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
        }
        for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h0, b = h1, c = h2, d = h3, e = h4;
        for (int i = 0; i < 80; i++) {
            uint32_t f, k;
            if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999u; }
            else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1u; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCu; }
            else { f = b ^ c ^ d; k = 0xCA62C1D6u; }
            const uint32_t temp = rol(a, 5) + f + e + k + w[i];
            e = d; d = c; c = rol(b, 30); b = a; a = temp;
        }
        h0 += a; h1 += b; h2 += c; h3 += d; h4 += e;
    }
    std::string out;
    for (uint32_t v : {h0, h1, h2, h3, h4})
        for (int i = 3; i >= 0; i--) out.push_back((char)((v >> (i * 8)) & 0xFF));
    return out;
}

inline std::string base64(const std::string& in) {
    static const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    size_t i = 0;
    for (; i + 2 < in.size(); i += 3) {
        const uint32_t v = ((uint32_t)(unsigned char)in[i] << 16) | ((uint32_t)(unsigned char)in[i + 1] << 8) |
                           (uint32_t)(unsigned char)in[i + 2];
        out.push_back(tbl[(v >> 18) & 63]); out.push_back(tbl[(v >> 12) & 63]);
        out.push_back(tbl[(v >> 6) & 63]);  out.push_back(tbl[v & 63]);
    }
    if (i + 1 == in.size()) {
        const uint32_t v = (uint32_t)(unsigned char)in[i] << 16;
        out.push_back(tbl[(v >> 18) & 63]); out.push_back(tbl[(v >> 12) & 63]); out += "==";
    } else if (i + 2 == in.size()) {
        const uint32_t v = ((uint32_t)(unsigned char)in[i] << 16) | ((uint32_t)(unsigned char)in[i + 1] << 8);
        out.push_back(tbl[(v >> 18) & 63]); out.push_back(tbl[(v >> 12) & 63]); out.push_back(tbl[(v >> 6) & 63]);
        out.push_back('=');
    }
    return out;
}

// The value a server must answer with for a given Sec-WebSocket-Key (RFC 6455 section 1.3).
inline std::string acceptKey(const std::string& clientKey) {
    return base64(sha1(clientKey + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"));
}

// ---- opening handshake ------------------------------------------------------------------------------------

// `random16` = 16 bytes the caller drew from a random source; the key is just their base64.
inline std::string makeKey(const unsigned char random16[16]) { return base64(std::string((const char*)random16, 16)); }

// The upgrade request. `extraHeaders` are complete lines ending in "\r\n" (none are needed for Jellyfin: the
// token travels in the URL's api_key). The caller keeps `key` to check the answer with.
inline std::string buildRequest(const std::string& host, int port, const std::string& path, const std::string& key,
                                const std::string& extraHeaders = std::string()) {
    return "GET " + path + " HTTP/1.1\r\nHost: " + host + ":" + std::to_string(port) +
           "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: " + key +
           "\r\nSec-WebSocket-Version: 13\r\n" + extraHeaders + "\r\n";
}

// Length of the response head (through the blank line) if `buf` holds all of it, else 0.
inline size_t responseHeadLength(const std::string& buf) {
    const size_t at = buf.find("\r\n\r\n");
    return at == std::string::npos ? 0 : at + 4;
}

inline std::string lowerCopy(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    return s;
}

// True when `head` is a 101 Switching Protocols answer that proves the server understood the upgrade (right
// Accept value). `error` says what was wrong otherwise -- shown to the user, so it is plain words.
inline bool checkResponse(const std::string& head, const std::string& key, std::string& error) {
    const size_t eol = head.find("\r\n");
    const std::string status = head.substr(0, eol);
    if (status.compare(0, 9, "HTTP/1.1 ") != 0 && status.compare(0, 9, "HTTP/1.0 ") != 0) {
        error = "the server did not answer like a web server";
        return false;
    }
    if (status.compare(9, 3, "101") != 0) {
        error = "the server refused the connection (" + status.substr(9) + ")";
        return false;
    }
    const std::string lowered = lowerCopy(head);
    const std::string tag = "\r\nsec-websocket-accept:";
    const size_t at = lowered.find(tag);
    if (at == std::string::npos) {
        error = "the server did not confirm the connection";
        return false;
    }
    size_t b = at + tag.size();
    size_t e = lowered.find("\r\n", b);
    if (e == std::string::npos) e = lowered.size();
    // The value is case-sensitive base64, so read it from the original text, not the lowered copy.
    std::string got = head.substr(b, e - b);
    while (!got.empty() && (got.front() == ' ' || got.front() == '\t')) got.erase(got.begin());
    while (!got.empty() && (got.back() == ' ' || got.back() == '\t')) got.pop_back();
    if (got != acceptKey(key)) {
        error = "the server's answer did not match (not a WebSocket server?)";
        return false;
    }
    return true;
}

// ---- frames -------------------------------------------------------------------------------------------------

enum Opcode { Continuation = 0x0, Text = 0x1, Binary = 0x2, Close = 0x8, Ping = 0x9, Pong = 0xA };

// One complete frame, FIN set, masked with `mask` (4 bytes: a client must mask every frame, with a fresh random
// key each time; the caller supplies it so this stays free of random state).
inline std::string encodeFrame(int opcode, const std::string& payload, const unsigned char mask[4]) {
    std::string out;
    out.push_back((char)(0x80 | (opcode & 0x0F)));
    const size_t n = payload.size();
    if (n < 126) {
        out.push_back((char)(0x80 | n));
    } else if (n <= 0xFFFF) {
        out.push_back((char)(0x80 | 126));
        out.push_back((char)((n >> 8) & 0xFF));
        out.push_back((char)(n & 0xFF));
    } else {
        out.push_back((char)(0x80 | 127));
        for (int i = 7; i >= 0; i--) out.push_back((char)(((uint64_t)n >> (i * 8)) & 0xFF));
    }
    out.append((const char*)mask, 4);
    for (size_t i = 0; i < n; i++) out.push_back((char)((unsigned char)payload[i] ^ mask[i & 3]));
    return out;
}

// One message the server sent: a whole text / binary message (fragments joined), or a control frame.
struct Message {
    int opcode = Text;
    std::string payload;
    int closeCode = 0; // Close frames: the status code, 0 if none was given
};

// Feeds on the bytes read off the socket, in whatever pieces they arrive, and hands back whole messages.
class FrameParser {
public:
    static const size_t kMaxMessageBytes = 1024 * 1024; // SyncPlay messages are small; a big queue is still < 1 MiB

    void feed(const char* data, size_t len) { buf_.append(data, len); }
    void feed(const std::string& s) { buf_ += s; }

    bool failed() const { return failed_; }
    const std::string& error() const { return error_; }

    // True and fills `out` when a complete message is available. Control frames (ping, pong, close) come out as
    // they arrive, even in the middle of a fragmented message. After a failure this keeps returning false.
    bool next(Message& out) {
        while (!failed_) {
            if (buf_.size() < 2) return false;
            const unsigned char b0 = (unsigned char)buf_[0], b1 = (unsigned char)buf_[1];
            const bool fin = (b0 & 0x80) != 0;
            const int op = b0 & 0x0F;
            if (b0 & 0x70) return fail("a frame used a reserved bit");
            const bool masked = (b1 & 0x80) != 0;
            uint64_t len = b1 & 0x7F;
            size_t pos = 2;
            if (len == 126) {
                if (buf_.size() < 4) return false;
                len = ((uint64_t)(unsigned char)buf_[2] << 8) | (unsigned char)buf_[3];
                pos = 4;
            } else if (len == 127) {
                if (buf_.size() < 10) return false;
                len = 0;
                for (int i = 0; i < 8; i++) len = (len << 8) | (unsigned char)buf_[2 + (size_t)i];
                pos = 10;
            }
            if (len > kMaxMessageBytes) return fail("a message was too large");
            unsigned char mask[4] = {0, 0, 0, 0};
            if (masked) {
                if (buf_.size() < pos + 4) return false;
                std::memcpy(mask, buf_.data() + pos, 4);
                pos += 4;
            }
            if (buf_.size() < pos + (size_t)len) return false;
            std::string payload = buf_.substr(pos, (size_t)len);
            if (masked)
                for (size_t i = 0; i < payload.size(); i++) payload[i] = (char)((unsigned char)payload[i] ^ mask[i & 3]);
            buf_.erase(0, pos + (size_t)len);

            if (op >= 0x8) { // control frame: must not be fragmented, at most 125 bytes
                if (!fin || len > 125) return fail("a control frame was malformed");
                out = Message();
                out.opcode = op;
                out.payload = payload;
                if (op == Close && payload.size() >= 2)
                    out.closeCode = ((unsigned char)payload[0] << 8) | (unsigned char)payload[1];
                return true;
            }
            if (op == Continuation) {
                if (!inMessage_) return fail("a continuation frame came without a message");
            } else {
                if (inMessage_) return fail("a new message started before the last one ended");
                inMessage_ = true;
                partOpcode_ = op;
                part_.clear();
            }
            part_ += payload;
            if (part_.size() > kMaxMessageBytes) return fail("a message was too large");
            if (fin) {
                inMessage_ = false;
                out = Message();
                out.opcode = partOpcode_;
                out.payload = std::move(part_);
                part_.clear();
                return true;
            }
        }
        return false;
    }

private:
    bool fail(const char* why) {
        failed_ = true;
        error_ = why;
        return false;
    }
    std::string buf_;
    std::string part_;
    int partOpcode_ = Text;
    bool inMessage_ = false;
    bool failed_ = false;
    std::string error_;
};

} // namespace ws
