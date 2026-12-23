// src/common/term_safe.h — gravc's standard error, made safe for a terminal.
//
// gravc prints text it did not write: a source line in a diagnostic, a path, a
// dependency's source or version from someone else's grav.toml, git's output. A
// control character in that text (ESC, a C1 control such as CSI or NEL, a line or
// paragraph separator, a bidirectional override) could clear the screen, move the
// cursor or forge a line on the developer's terminal. TermSafeBuf sits in front of
// std::cerr and writes each such sequence as a visible escape (\x1b, \u{009b}),
// keeping newlines and tabs; gravc itself never prints control codes.
#pragma once

#include <cstdio>
#include <iostream>
#include <streambuf>
#include <string>

namespace grav {

// The length of a well-formed UTF-8 sequence at p (n bytes left), or 0.
inline int utf8SeqLen(const unsigned char *p, size_t n) {
    unsigned char c = p[0];
    if (c < 0x80) return 1;
    if (c < 0xC2 || c > 0xF4) return 0;
    if (c < 0xE0) return n >= 2 && (p[1] & 0xC0) == 0x80 ? 2 : 0;
    if (c < 0xF0) {
        if (n < 3 || (p[1] & 0xC0) != 0x80 || (p[2] & 0xC0) != 0x80) return 0;
        if ((c == 0xE0 && p[1] < 0xA0) || (c == 0xED && p[1] >= 0xA0)) return 0;
        return 3;
    }
    if (n < 4 || (p[1] & 0xC0) != 0x80 || (p[2] & 0xC0) != 0x80 || (p[3] & 0xC0) != 0x80) return 0;
    if ((c == 0xF0 && p[1] < 0x90) || (c == 0xF4 && p[1] >= 0x90)) return 0;
    return 4;
}

// `s` with every control sequence a terminal would act on written as an escape;
// newlines and tabs are kept.
inline std::string termSafe(const std::string &s) {
    static const char hx[] = "0123456789abcdef";
    std::string out;
    out.reserve(s.size());
    const unsigned char *p = reinterpret_cast<const unsigned char *>(s.data());
    size_t n = s.size();
    for (size_t i = 0; i < n;) {
        unsigned char c = p[i];
        if (c < 0x80) {
            if ((c < 0x20 && c != '\n' && c != '\t') || c == 0x7F) {
                out += "\\x"; out += hx[c >> 4]; out += hx[c & 15];
            } else {
                out += static_cast<char>(c);
            }
            i++;
            continue;
        }
        int k = utf8SeqLen(p + i, n - i);
        if (k == 0) { out += "\\x"; out += hx[c >> 4]; out += hx[c & 15]; i++; continue; }
        bool ctl = (k == 2 && c == 0xC2 && p[i + 1] < 0xA0) ||
                   (k == 3 && c == 0xE2 && ((p[i + 1] == 0x80 && p[i + 2] >= 0xA8 && p[i + 2] <= 0xAE) ||
                                            (p[i + 1] == 0x81 && p[i + 2] >= 0xA6 && p[i + 2] <= 0xA9)));
        if (ctl) {
            unsigned cp = k == 2 ? ((p[i] & 0x1Fu) << 6 | (p[i + 1] & 0x3Fu))
                                 : ((p[i] & 0x0Fu) << 12 | (p[i + 1] & 0x3Fu) << 6 | (p[i + 2] & 0x3Fu));
            char b[12];
            std::snprintf(b, sizeof b, "\\u{%04x}", cp);
            out += b;
        } else {
            out.append(s, i, static_cast<size_t>(k));
        }
        i += static_cast<size_t>(k);
    }
    return out;
}

// A stream buffer that collects a line (or whatever comes before a flush) and
// passes it on through termSafe. A UTF-8 sequence cut short at a flush waits for
// the rest.
class TermSafeBuf : public std::streambuf {
public:
    explicit TermSafeBuf(std::streambuf *to) : to_(to) {}
    ~TermSafeBuf() override { flushAll(true); }

    // Puts one in front of std::cerr for the rest of the process.
    static void install() {
        static TermSafeBuf buf(std::cerr.rdbuf());
        std::cerr.rdbuf(&buf);
    }

protected:
    int overflow(int ch) override {
        if (ch == traits_type::eof()) return 0;
        pending_ += static_cast<char>(ch);
        if (ch == '\n') flushAll(false);
        return ch;
    }
    std::streamsize xsputn(const char *s, std::streamsize n) override {
        pending_.append(s, static_cast<size_t>(n));
        if (pending_.find('\n') != std::string::npos) flushAll(false);
        return n;
    }
    int sync() override {
        flushAll(false);
        return to_->pubsync();
    }

private:
    void flushAll(bool all) {
        if (pending_.empty()) return;
        // keep back the start of a UTF-8 character that has not arrived whole
        size_t keep = 0;
        if (!all) {
            size_t n = pending_.size();
            for (size_t back = 1; back <= 3 && back <= n; ++back) {
                unsigned char c = static_cast<unsigned char>(pending_[n - back]);
                if ((c & 0xC0) == 0x80) continue;
                int need = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
                if (need > static_cast<int>(back) && c >= 0xC2 && c <= 0xF4) keep = back;
                break;
            }
        }
        std::string safe = termSafe(pending_.substr(0, pending_.size() - keep));
        to_->sputn(safe.data(), static_cast<std::streamsize>(safe.size()));
        pending_.erase(0, pending_.size() - keep);
    }
    std::streambuf *to_;
    std::string pending_;
};

} // namespace grav
