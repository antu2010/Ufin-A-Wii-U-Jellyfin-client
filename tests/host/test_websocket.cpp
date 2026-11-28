// websocket.h: the handshake maths (against the RFC's own examples) and the frame encoder / parser.
#include "check.h"
#include "websocket.h"

static std::string hex(const std::string& s) {
    static const char* d = "0123456789abcdef";
    std::string o;
    for (unsigned char c : s) { o.push_back(d[c >> 4]); o.push_back(d[c & 15]); }
    return o;
}

// A server frame (unmasked).
static std::string serverFrame(int op, const std::string& payload, bool fin = true) {
    std::string out;
    out.push_back((char)((fin ? 0x80 : 0) | op));
    if (payload.size() < 126) out.push_back((char)payload.size());
    else if (payload.size() <= 0xFFFF) { out.push_back(126); out.push_back((char)(payload.size() >> 8)); out.push_back((char)(payload.size() & 255)); }
    else { out.push_back(127); for (int i = 7; i >= 0; i--) out.push_back((char)(((uint64_t)payload.size() >> (i * 8)) & 255)); }
    return out + payload;
}

int main() {
    // SHA-1 / base64 known answers.
    CHECK_STR(hex(ws::sha1("abc")), "a9993e364706816aba3e25717850c26c9cd0d89d");
    CHECK_STR(hex(ws::sha1("")), "da39a3ee5e6b4b0d3255bfef95601890afd80709");
    CHECK_STR(hex(ws::sha1(std::string(1000, 'a'))), "291e9a6c66994949b57ba5e650361e98fc36b1ba");
    CHECK_STR(ws::base64(""), "");
    CHECK_STR(ws::base64("f"), "Zg==");
    CHECK_STR(ws::base64("fo"), "Zm8=");
    CHECK_STR(ws::base64("foo"), "Zm9v");
    CHECK_STR(ws::base64("foobar"), "Zm9vYmFy");
    // RFC 6455 section 1.3's worked example.
    CHECK_STR(ws::acceptKey("dGhlIHNhbXBsZSBub25jZQ=="), "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");

    // Request text.
    const unsigned char rnd[16] = {0};
    const std::string key = ws::makeKey(rnd);
    CHECK_EQ(key.size(), (size_t)24);
    const std::string req = ws::buildRequest("192.168.1.5", 8096, "/socket?api_key=abc&deviceId=x", key);
    CHECK(req.compare(0, 33, "GET /socket?api_key=abc&deviceId=") == 0);
    CHECK(req.find("Host: 192.168.1.5:8096\r\n") != std::string::npos);
    CHECK(req.find("Upgrade: websocket\r\n") != std::string::npos);
    CHECK(req.find("Sec-WebSocket-Version: 13\r\n") != std::string::npos);
    CHECK(req.size() >= 4 && req.compare(req.size() - 4, 4, "\r\n\r\n") == 0);

    // Response checking.
    const std::string good = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                             "Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n\r\n";
    std::string err;
    CHECK(ws::checkResponse(good, "dGhlIHNhbXBsZSBub25jZQ==", err));
    // Header names are case-insensitive; the value is not.
    CHECK(ws::checkResponse("HTTP/1.1 101 x\r\nsec-websocket-accept:   s3pPLMBiTxaQ9kYGzzhZRbK+xOo=  \r\n\r\n", "dGhlIHNhbXBsZSBub25jZQ==", err));
    CHECK(!ws::checkResponse("HTTP/1.1 101 x\r\nSec-WebSocket-Accept: S3PPLMBITXAQ9KYGZZHZRBK+XOO=\r\n\r\n", "dGhlIHNhbXBsZSBub25jZQ==", err));
    CHECK(!ws::checkResponse(good, "someOtherKey", err));
    CHECK(!ws::checkResponse("HTTP/1.1 200 OK\r\n\r\n", "k", err));
    CHECK(err.find("200") != std::string::npos);
    CHECK(!ws::checkResponse("HTTP/1.1 401 Unauthorized\r\n\r\n", "k", err));
    CHECK(err.find("401") != std::string::npos);
    CHECK(!ws::checkResponse("HTTP/1.1 101 x\r\n\r\n", "k", err)); // no Accept at all
    CHECK(!ws::checkResponse("garbage", "k", err));
    CHECK_EQ(ws::responseHeadLength("HTTP/1.1 101 x\r\nA: b\r\n"), (size_t)0);
    CHECK_EQ(ws::responseHeadLength("HTTP/1.1 101 x\r\n\r\nLEFTOVER"), (size_t)18);

    // Client frames are masked, FIN set, and the payload round-trips through the parser's unmasking.
    const unsigned char mask[4] = {0x37, 0xFA, 0x21, 0x3D};
    const std::string f = ws::encodeFrame(ws::Text, "Hello", mask);
    CHECK_EQ((unsigned char)f[0], (unsigned char)0x81);
    CHECK_EQ((unsigned char)f[1], (unsigned char)(0x80 | 5));
    CHECK_EQ(f.size(), (size_t)(2 + 4 + 5));
    // RFC 6455 section 5.7's example: a masked "Hello" with mask 37 fa 21 3d.
    CHECK_STR(hex(f), "818537fa213d7f9f4d5158");
    {
        ws::FrameParser p;
        p.feed(f);
        ws::Message m;
        CHECK(p.next(m));
        CHECK_EQ(m.opcode, (int)ws::Text);
        CHECK_STR(m.payload, "Hello");
        CHECK(!p.next(m));
    }
    // 16-bit and 64-bit lengths.
    for (size_t n : {125u, 126u, 300u, 65535u, 65536u, 200000u}) {
        const std::string payload(n, 'x');
        ws::FrameParser p;
        p.feed(ws::encodeFrame(ws::Binary, payload, mask));
        ws::Message m;
        CHECK(p.next(m));
        CHECK_EQ(m.payload.size(), n);
        CHECK_EQ(m.opcode, (int)ws::Binary);
        ws::FrameParser q;
        q.feed(serverFrame(ws::Text, payload));
        CHECK(q.next(m));
        CHECK_EQ(m.payload.size(), n);
    }

    // Bytes arriving one at a time still give one message.
    {
        ws::FrameParser p;
        const std::string wire = serverFrame(ws::Text, "{\"a\":1}") + serverFrame(ws::Text, "second");
        ws::Message m;
        int got = 0;
        std::string firstText;
        for (char c : wire) {
            p.feed(&c, 1);
            while (p.next(m)) { if (got == 0) firstText = m.payload; got++; }
        }
        CHECK_EQ(got, 2);
        CHECK_STR(firstText, "{\"a\":1}");
    }

    // Fragmented message with a ping in the middle: the ping comes out first, then the joined message.
    {
        ws::FrameParser p;
        p.feed(serverFrame(ws::Text, "Hel", false));
        p.feed(serverFrame(ws::Ping, "p"));
        p.feed(serverFrame(ws::Continuation, "lo", true));
        ws::Message m;
        CHECK(p.next(m));
        CHECK_EQ(m.opcode, (int)ws::Ping);
        CHECK_STR(m.payload, "p");
        CHECK(p.next(m));
        CHECK_EQ(m.opcode, (int)ws::Text);
        CHECK_STR(m.payload, "Hello");
        CHECK(!p.failed());
    }

    // Close frame with a status code and reason.
    {
        ws::FrameParser p;
        p.feed(serverFrame(ws::Close, std::string("\x03\xE8", 2) + "bye"));
        ws::Message m;
        CHECK(p.next(m));
        CHECK_EQ(m.opcode, (int)ws::Close);
        CHECK_EQ(m.closeCode, 1000);
    }
    {
        ws::FrameParser p; // close with no body
        p.feed(serverFrame(ws::Close, ""));
        ws::Message m;
        CHECK(p.next(m));
        CHECK_EQ(m.closeCode, 0);
    }

    // A server that masks its frames (against the RFC) is still read correctly.
    {
        ws::FrameParser p;
        p.feed(f);
        ws::Message m;
        CHECK(p.next(m));
        CHECK_STR(m.payload, "Hello");
    }

    // Malformed input fails cleanly and stays failed.
    {
        ws::FrameParser p;
        p.feed(std::string("\xC1\x01x", 3)); // RSV1 set: a compression extension we never offered
        ws::Message m;
        CHECK(!p.next(m));
        CHECK(p.failed());
        p.feed(serverFrame(ws::Text, "ok"));
        CHECK(!p.next(m));
    }
    {
        ws::FrameParser p;
        p.feed(serverFrame(ws::Continuation, "x")); // continuation with nothing to continue
        ws::Message m;
        CHECK(!p.next(m));
        CHECK(p.failed());
    }
    {
        ws::FrameParser p;
        p.feed(serverFrame(ws::Text, "a", false));
        p.feed(serverFrame(ws::Text, "b")); // a new message before the old one finished
        ws::Message m;
        CHECK(!p.next(m));
        CHECK(p.failed());
    }
    {
        ws::FrameParser p;
        p.feed(serverFrame(ws::Ping, "x", false)); // fragmented control frame
        ws::Message m;
        CHECK(!p.next(m));
        CHECK(p.failed());
    }
    {
        ws::FrameParser p; // claims 2 GiB
        p.feed(std::string("\x81\x7F\x00\x00\x00\x00\x80\x00\x00\x00", 10));
        ws::Message m;
        CHECK(!p.next(m));
        CHECK(p.failed());
        CHECK(std::string(p.error()).find("large") != std::string::npos);
    }
    {
        ws::FrameParser p; // incomplete header is just "not yet"
        p.feed("\x81", 1);
        ws::Message m;
        CHECK(!p.next(m));
        CHECK(!p.failed());
    }

    return check::finish("test_websocket");
}
