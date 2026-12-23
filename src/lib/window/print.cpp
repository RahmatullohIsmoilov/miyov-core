// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-window printing (see miyov/print.h).
//
// Pages arrive as RGBA images and are kept as RGB composited over white
// (3 bytes per pixel, only while a job exists). From there:
//
//   PDF      a small writer: one image XObject per page, Flate-compressed by
//            the deflate coder below (LZ77 with hash chains, fixed Huffman
//            codes: page images are mostly runs, which it shrinks ~100x).
//   Linux    the PDF goes to a private temporary file, then `lp` (CUPS)
//            queues it; printers come from `lpstat`. The dialog is the XDG
//            Desktop Portal's PreparePrint (its settings, then our lp: the
//            portal's own Print needs fd passing, which our bus lacks).
//   Windows  GDI on the printer's DC (DEVMODE with paper, copies,
//            orientation, color), pages drawn with StretchDIBits; printers
//            from EnumPrintersW; the dialog is PrintDlgExW.
//
// Submitted jobs run on a helper thread of their own that ends with the job;
// results reach the UI thread through post_ui(). Nothing runs while idle.

#include "desktop_impl.hpp"
#include <miyov_abi.hpp>
#include "miyov/print.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <commdlg.h>
#include <winspool.h>
#elif defined(__linux__)
#include "dbus.hpp"

#include <fcntl.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>

extern char **environ;
#endif

struct mv_print_job {
    std::string title;
    std::string printer;
    std::string output_file;
    mv_print_page_size size{};
    uint32_t copies = 1;
    uint32_t flags = 0;
    struct Page {
        int32_t width = 0;
        int32_t height = 0;
        std::vector<uint8_t> rgb; // tightly packed
    };
    std::vector<Page> pages;
};

namespace miyov::window::print {

namespace {

bool backend_off() {
    return miyov::window::get_env("MIYOV_PRINT_BACKEND") == "none";
}

// Letter where it is the custom paper, else A4.
bool letter_by_default() {
#if defined(_WIN32)
    wchar_t buf[8] = {};
    if (GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_IPAPERSIZE, buf, 8) > 0) {
        return std::wcstol(buf, nullptr, 10) == 1; // DMPAPER_LETTER
    }
    return false;
#else
    const char *v = nullptr;
    for (const char *var : {"LC_PAPER", "LC_ALL", "LANG"}) {
        v = std::getenv(var);
        if (v != nullptr && v[0] != '\0') {
            break;
        }
    }
    if (v == nullptr) {
        return false;
    }
    const std::string s = v;
    for (const char *region : {"_US", "_CA", "_MX", "_PH", "_CL", "_CO", "_VE", "_PR", "_GT", "_CR", "_SV"}) {
        if (s.find(region) != std::string::npos) {
            return true;
        }
    }
    return false;
#endif
}

mv_result page_size_of(const mv_print_job_desc &d, mv_print_page_size &out) {
    float w = d.paper_width_mm;
    float h = d.paper_height_mm;
    if (!(w > 0.0f) || !(h > 0.0f)) {
        const bool letter = letter_by_default();
        w = letter ? MV_PAPER_LETTER_WIDTH_MM : MV_PAPER_A4_WIDTH_MM;
        h = letter ? MV_PAPER_LETTER_HEIGHT_MM : MV_PAPER_A4_HEIGHT_MM;
    }
    if (!std::isfinite(w) || !std::isfinite(h) || w > 5000.0f || h > 5000.0f) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if ((d.flags & MV_PRINT_LANDSCAPE) != 0U) {
        std::swap(w, h);
    }
    const float dpi = d.dpi == 0.0f ? 150.0f : d.dpi;
    if (!(dpi >= 72.0f && dpi <= 1200.0f)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    out.width_mm = w;
    out.height_mm = h;
    out.dpi = dpi;
    out.width_px = static_cast<int32_t>(std::lround(w / 25.4f * dpi));
    out.height_px = static_cast<int32_t>(std::lround(h / 25.4f * dpi));
    return MV_OK;
}

// ---- deflate (RFC 1951, fixed Huffman) in a zlib stream (RFC 1950) -----------------------

class BitWriter {
  public:
    explicit BitWriter(std::string &out) : out_(out) {}
    void bits(uint32_t value, int count) { // LSB first
        acc_ |= static_cast<uint64_t>(value) << n_;
        n_ += count;
        while (n_ >= 8) {
            out_.push_back(static_cast<char>(acc_ & 0xFFU));
            acc_ >>= 8;
            n_ -= 8;
        }
    }
    void huffman(uint32_t code, int len) { // codes go MSB first
        uint32_t rev = 0;
        for (int i = 0; i < len; ++i) {
            rev = (rev << 1) | ((code >> i) & 1U);
        }
        bits(rev, len);
    }
    void flush() {
        if (n_ > 0) {
            out_.push_back(static_cast<char>(acc_ & 0xFFU));
        }
        acc_ = 0;
        n_ = 0;
    }

  private:
    std::string &out_;
    uint64_t acc_ = 0;
    int n_ = 0;
};

void put_literal(BitWriter &w, uint32_t v) {
    if (v <= 143) {
        w.huffman(0x30 + v, 8);
    } else if (v <= 255) {
        w.huffman(0x190 + (v - 144), 9);
    } else if (v <= 279) {
        w.huffman(v - 256, 7);
    } else {
        w.huffman(0xC0 + (v - 280), 8);
    }
}

constexpr uint16_t kLenBase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                   31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr uint8_t kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
constexpr uint16_t kDistBase[30] = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
                                    193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
constexpr uint8_t kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

void put_match(BitWriter &w, uint32_t len, uint32_t dist) {
    int li = 28;
    while (kLenBase[li] > len) {
        --li;
    }
    put_literal(w, 257 + static_cast<uint32_t>(li));
    w.bits(len - kLenBase[li], kLenExtra[li]);
    int di = 29;
    while (kDistBase[di] > dist) {
        --di;
    }
    w.huffman(static_cast<uint32_t>(di), 5);
    w.bits(dist - kDistBase[di], kDistExtra[di]);
}

std::string zlib_compress(const uint8_t *data, size_t size) {
    std::string out;
    out.reserve(size / 16 + 64);
    out.push_back(static_cast<char>(0x78));
    out.push_back(static_cast<char>(0x01));
    BitWriter w(out);
    w.bits(1, 1); // BFINAL
    w.bits(1, 2); // BTYPE = fixed Huffman
    constexpr uint32_t kWindow = 32768;
    constexpr uint32_t kHashSize = 1U << 15;
    constexpr int kMaxChain = 24;
    std::vector<int32_t> head(kHashSize, -1);
    std::vector<int32_t> prev(kWindow, -1);
    auto hash = [data](size_t i) {
        const uint32_t v = static_cast<uint32_t>(data[i]) | (static_cast<uint32_t>(data[i + 1]) << 8) |
                           (static_cast<uint32_t>(data[i + 2]) << 16);
        return (v * 2654435761U) >> 17;
    };
    auto insert = [&](size_t i) {
        if (i + 2 < size) {
            const uint32_t h = hash(i);
            prev[i % kWindow] = head[h];
            head[h] = static_cast<int32_t>(i);
        }
    };
    size_t i = 0;
    while (i < size) {
        uint32_t best_len = 0;
        uint32_t best_dist = 0;
        if (i + 2 < size) {
            int32_t cand = head[hash(i)];
            const size_t max_len = std::min<size_t>(258, size - i);
            for (int chain = 0; cand >= 0 && chain < kMaxChain; ++chain) {
                const size_t c = static_cast<size_t>(cand);
                if (i - c > kWindow - 1 || c >= i) {
                    break;
                }
                size_t len = 0;
                while (len < max_len && data[c + len] == data[i + len]) {
                    ++len;
                }
                if (len > best_len) {
                    best_len = static_cast<uint32_t>(len);
                    best_dist = static_cast<uint32_t>(i - c);
                    if (len == max_len) {
                        break;
                    }
                }
                const int32_t p = prev[c % kWindow];
                if (p >= cand) {
                    break;
                }
                cand = p;
            }
        }
        if (best_len >= 3) {
            put_match(w, best_len, best_dist);
            for (size_t k = 0; k < best_len; ++k) {
                insert(i + k);
            }
            i += best_len;
        } else {
            put_literal(w, data[i]);
            insert(i);
            ++i;
        }
    }
    put_literal(w, 256); // end of block
    w.flush();
    uint32_t a = 1;
    uint32_t b = 0;
    for (size_t k = 0; k < size; ++k) {
        a = (a + data[k]) % 65521U;
        b = (b + a) % 65521U;
    }
    const uint32_t adler = (b << 16) | a;
    for (int s = 24; s >= 0; s -= 8) {
        out.push_back(static_cast<char>((adler >> s) & 0xFFU));
    }
    return out;
}

// ---- PDF -------------------------------------------------------------------------------

std::u16string utf16(const std::string &s) {
    std::u16string out;
    for (size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        uint32_t cp = 0xFFFD;
        size_t n = 1;
        if (c < 0x80) {
            cp = c;
        } else if ((c >> 5) == 6 && i + 1 < s.size()) {
            cp = ((c & 0x1FU) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3FU);
            n = 2;
        } else if ((c >> 4) == 14 && i + 2 < s.size()) {
            cp = ((c & 0x0FU) << 12) | ((static_cast<unsigned char>(s[i + 1]) & 0x3FU) << 6) |
                 (static_cast<unsigned char>(s[i + 2]) & 0x3FU);
            n = 3;
        } else if ((c >> 3) == 30 && i + 3 < s.size()) {
            cp = ((c & 0x07U) << 18) | ((static_cast<unsigned char>(s[i + 1]) & 0x3FU) << 12) |
                 ((static_cast<unsigned char>(s[i + 2]) & 0x3FU) << 6) | (static_cast<unsigned char>(s[i + 3]) & 0x3FU);
            n = 4;
        }
        i += n;
        if (cp >= 0x10000) {
            cp -= 0x10000;
            out.push_back(static_cast<char16_t>(0xD800 + (cp >> 10)));
            out.push_back(static_cast<char16_t>(0xDC00 + (cp & 0x3FF)));
        } else {
            out.push_back(static_cast<char16_t>(cp));
        }
    }
    return out;
}

std::string pdf_text(const std::string &s) {
    const bool ascii = std::all_of(s.begin(), s.end(), [](char c) {
        const auto u = static_cast<unsigned char>(c);
        return u >= 0x20 && u < 0x7F;
    });
    if (ascii) {
        std::string out = "(";
        for (const char c : s) {
            if (c == '(' || c == ')' || c == '\\') {
                out += '\\';
            }
            out += c;
        }
        return out + ")";
    }
    std::string out = "<FEFF";
    char buf[8];
    for (const char16_t u : utf16(s)) {
        std::snprintf(buf, sizeof(buf), "%04X", static_cast<unsigned>(u));
        out += buf;
    }
    return out + ">";
}

std::string fmt(double v) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.3f", v);
    return buf;
}

std::string build_pdf(const mv_print_job &job) {
    std::string pdf = "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n";
    std::vector<size_t> offsets;
    auto begin_obj = [&]() {
        offsets.push_back(pdf.size());
        pdf += std::to_string(offsets.size()) + " 0 obj\n";
    };
    const size_t n = job.pages.size();
    const double pw = job.size.width_mm / 25.4 * 72.0;
    const double ph = job.size.height_mm / 25.4 * 72.0;
    const bool gray = (job.flags & MV_PRINT_GRAYSCALE) != 0U;
    begin_obj(); // 1
    pdf += "<< /Type /Catalog /Pages 2 0 R >>\nendobj\n";
    begin_obj(); // 2
    pdf += "<< /Type /Pages /Count " + std::to_string(n) + " /Kids [";
    for (size_t i = 0; i < n; ++i) {
        pdf += std::to_string(4 + i * 3) + " 0 R ";
    }
    pdf += "] >>\nendobj\n";
    begin_obj(); // 3
    pdf += "<< /Title " + pdf_text(job.title.empty() ? std::string("Document") : job.title) +
           " /Producer (MiyovUI) >>\nendobj\n";
    for (size_t i = 0; i < n; ++i) {
        const mv_print_job::Page &p = job.pages[i];
        const double iw = p.width * 72.0 / job.size.dpi;
        const double ih = p.height * 72.0 / job.size.dpi;
        const double x = (pw - iw) / 2.0;
        const double y = (ph - ih) / 2.0;
        begin_obj(); // page
        pdf += "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 " + fmt(pw) + " " + fmt(ph) + "] /Resources << /XObject << /Im0 " +
               std::to_string(6 + i * 3) + " 0 R >> >> /Contents " + std::to_string(5 + i * 3) + " 0 R >>\nendobj\n";
        const std::string content =
            "q " + fmt(iw) + " 0 0 " + fmt(ih) + " " + fmt(x) + " " + fmt(y) + " cm /Im0 Do Q\n";
        begin_obj(); // contents
        pdf += "<< /Length " + std::to_string(content.size()) + " >>\nstream\n" + content + "endstream\nendobj\n";
        std::string pixels;
        if (gray) {
            std::vector<uint8_t> g(static_cast<size_t>(p.width) * static_cast<size_t>(p.height));
            for (size_t k = 0; k < g.size(); ++k) {
                const uint8_t *px = &p.rgb[k * 3];
                g[k] = static_cast<uint8_t>((px[0] * 77U + px[1] * 150U + px[2] * 29U) >> 8);
            }
            pixels = zlib_compress(g.data(), g.size());
        } else {
            pixels = zlib_compress(p.rgb.data(), p.rgb.size());
        }
        begin_obj(); // image
        pdf += "<< /Type /XObject /Subtype /Image /Width " + std::to_string(p.width) + " /Height " +
               std::to_string(p.height) + " /ColorSpace " + (gray ? "/DeviceGray" : "/DeviceRGB") +
               " /BitsPerComponent 8 /Interpolate true /Filter /FlateDecode /Length " + std::to_string(pixels.size()) +
               " >>\nstream\n";
        pdf += pixels;
        pdf += "\nendstream\nendobj\n";
    }
    const size_t xref = pdf.size();
    pdf += "xref\n0 " + std::to_string(offsets.size() + 1) + "\n0000000000 65535 f \n";
    char line[32];
    for (const size_t off : offsets) {
        std::snprintf(line, sizeof(line), "%010zu 00000 n \n", off);
        pdf += line;
    }
    pdf += "trailer\n<< /Size " + std::to_string(offsets.size() + 1) + " /Root 1 0 R /Info 3 0 R >>\nstartxref\n" +
           std::to_string(xref) + "\n%%EOF\n";
    return pdf;
}

std::FILE *open_file(const std::string &path) {
#if defined(_WIN32)
    const int n = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
    if (n <= 0) {
        return nullptr;
    }
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, w.data(), n);
    std::FILE *f = nullptr;
    return _wfopen_s(&f, w.c_str(), L"wb") == 0 ? f : nullptr;
#else
    return std::fopen(path.c_str(), "wb");
#endif
}

mv_result write_pdf(const mv_print_job &job, const std::string &path) {
    std::string pdf;
    try {
        pdf = build_pdf(job);
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    std::FILE *f = open_file(path);
    if (f == nullptr) {
        return MV_ERROR_NOT_FOUND;
    }
    const size_t wrote = std::fwrite(pdf.data(), 1, pdf.size(), f);
    const int closed = std::fclose(f);
    return wrote == pdf.size() && closed == 0 ? MV_OK : MV_ERROR_PLATFORM;
}

std::string base_name(const std::string &path) {
    const size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

// ---- platforms -----------------------------------------------------------------------------

struct Outcome {
    mv_result status = MV_ERROR_UNKNOWN;
    std::string detail;
};

#if defined(__linux__)

// Run argv (PATH lookup), capturing stdout; 127 = could not start.
int run(const std::vector<std::string> &argv, std::string &out) {
    int pipefd[2] = {-1, -1};
    if (pipe2(pipefd, O_CLOEXEC) != 0) {
        return 127;
    }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, pipefd[1], STDOUT_FILENO);
    posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    std::vector<char *> args;
    for (const std::string &a : argv) {
        args.push_back(const_cast<char *>(a.c_str()));
    }
    args.push_back(nullptr);
    pid_t pid = -1;
    const int spawned = posix_spawnp(&pid, args[0], &actions, nullptr, args.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    close(pipefd[1]);
    if (spawned != 0) {
        close(pipefd[0]);
        return 127;
    }
    char buf[4096];
    for (;;) {
        const ssize_t n = read(pipefd[0], buf, sizeof(buf));
        if (n > 0) {
            out.append(buf, static_cast<size_t>(n));
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            break;
        }
    }
    close(pipefd[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : 255;
}

Outcome platform_print(const mv_print_job &job) {
    Outcome o;
    const char *tmp = std::getenv("TMPDIR");
    std::string path = std::string(tmp != nullptr && tmp[0] != '\0' ? tmp : "/tmp") + "/miyov-print-XXXXXX.pdf";
    std::vector<char> name(path.begin(), path.end());
    name.push_back('\0');
    const int fd = mkstemps(name.data(), 4);
    if (fd < 0) {
        o.status = MV_ERROR_PLATFORM;
        o.detail = "could not create a temporary file";
        return o;
    }
    close(fd);
    path = name.data();
    o.status = write_pdf(job, path);
    if (o.status != MV_OK) {
        unlink(path.c_str());
        o.detail = "could not write the PDF";
        return o;
    }
    std::vector<std::string> argv{"lp"};
    if (!job.printer.empty()) {
        argv.push_back("-d");
        argv.push_back(job.printer);
    }
    argv.push_back("-n");
    argv.push_back(std::to_string(job.copies));
    argv.push_back("-t");
    argv.push_back(job.title.empty() ? std::string("Document") : job.title);
    if ((job.flags & MV_PRINT_GRAYSCALE) != 0U) {
        argv.push_back("-o");
        argv.push_back("print-color-mode=monochrome");
    }
    argv.push_back("--");
    argv.push_back(path);
    std::string out;
    const int code = run(argv, out);
    unlink(path.c_str()); // lp has copied it into the spool
    if (code == 127) {
        o.status = MV_ERROR_UNSUPPORTED;
        o.detail = "no lp command (CUPS is not installed)";
    } else if (code != 0) {
        o.status = MV_ERROR_PLATFORM;
        o.detail = "lp failed";
    } else {
        o.status = MV_OK;
        o.detail = "sent to " + (job.printer.empty() ? std::string("the default printer") : job.printer) + " (lp)";
    }
    return o;
}

mv_result platform_enumerate(mv_printer_fn fn, void *userdata) {
    std::string names;
    if (run({"lpstat", "-e"}, names) == 127) {
        return MV_ERROR_UNSUPPORTED;
    }
    std::string def;
    run({"lpstat", "-d"}, def);
    std::string default_name;
    const size_t colon = def.find(':');
    if (colon != std::string::npos && def.find("no system default") == std::string::npos) {
        default_name = def.substr(colon + 1);
        default_name.erase(0, default_name.find_first_not_of(" \t"));
        while (!default_name.empty() && (default_name.back() == '\n' || default_name.back() == ' ')) {
            default_name.pop_back();
        }
    }
    std::vector<std::string> list;
    size_t start = 0;
    while (start < names.size()) {
        size_t end = names.find('\n', start);
        if (end == std::string::npos) {
            end = names.size();
        }
        std::string n = names.substr(start, end - start);
        if (!n.empty()) {
            list.push_back(n);
        }
        start = end + 1;
    }
    std::stable_partition(list.begin(), list.end(), [&](const std::string &n) { return n == default_name; });
    for (const std::string &n : list) {
        fn(n.c_str(), n == default_name, userdata);
    }
    return MV_OK;
}

std::atomic<uint32_t> tokens{0};

struct DialogRequest {
    std::string parent;
    std::string title;
    uint32_t page_count = 0;
    mv_print_job_desc initial{};
    std::string printer;
};

struct DialogAnswer {
    mv_result status = MV_ERROR_UNSUPPORTED;
    std::string printer;
    uint32_t copies = 1;
    bool landscape = false;
    uint32_t first = 0;
    uint32_t last = 0;
};

using dbus::Bus;
using dbus::Message;
using dbus::Value;
using dbus::Writer;

void key(Writer &w, const char *k) {
    w.dict_entry_begin();
    w.str(k);
}

void portal_dialog(DialogRequest r, std::function<void(DialogAnswer)> done) {
    Bus *bus = Bus::session();
    if (bus == nullptr) {
        done(DialogAnswer{});
        return;
    }
    bus->run([bus, r, done]() {
        std::string sender = bus->unique_name();
        if (!sender.empty() && sender[0] == ':') {
            sender.erase(0, 1);
        }
        std::replace(sender.begin(), sender.end(), '.', '_');
        const std::string token = "miyovprint" + std::to_string(++tokens);
        const std::string handle = "/org/freedesktop/portal/desktop/request/" + sender + "/" + token;
        auto match = std::make_shared<uint32_t>(0);
        auto finished = std::make_shared<bool>(false);
        auto on_response = [bus, done, match, finished](const Message &sig) {
            if (*finished) {
                return;
            }
            *finished = true;
            bus->remove_match(*match);
            DialogAnswer a;
            std::vector<Value> args;
            if (!sig.args(args) || args.size() < 2) {
                a.status = MV_ERROR_PLATFORM;
                done(a);
                return;
            }
            const uint32_t response = args[0].as_u32();
            if (response != 0) {
                a.status = response == 1 ? MV_ERROR_CANCELLED : MV_ERROR_PLATFORM;
                done(a);
                return;
            }
            a.status = MV_OK;
            if (const Value *settings = args[1].find("settings")) {
                if (const Value *p = settings->find("printer")) {
                    a.printer = p->as_str();
                }
                if (const Value *c = settings->find("n-copies")) {
                    a.copies = static_cast<uint32_t>(std::max(1L, std::strtol(c->as_str().c_str(), nullptr, 10)));
                }
                if (const Value *o = settings->find("orientation")) {
                    a.landscape = o->as_str() == "landscape" || o->as_str() == "reverse_landscape";
                }
                const Value *pages = settings->find("print-pages");
                const Value *ranges = settings->find("page-ranges");
                if (pages != nullptr && pages->as_str() == "ranges" && ranges != nullptr) {
                    const std::string &rs = ranges->as_str();
                    char *end = nullptr;
                    const long lo = std::strtol(rs.c_str(), &end, 10);
                    long hi = lo;
                    if (end != nullptr && *end == '-') {
                        hi = std::strtol(end + 1, nullptr, 10);
                    }
                    // GTK page ranges count from 0.
                    if (lo >= 0 && hi >= lo) {
                        a.first = static_cast<uint32_t>(lo + 1);
                        a.last = static_cast<uint32_t>(hi + 1);
                    }
                }
            }
            done(a);
        };
        *match = bus->add_match("", handle, "org.freedesktop.portal.Request", "Response", "", on_response);
        Message m = Message::call("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
                                  "org.freedesktop.portal.Print", "PreparePrint");
        Writer w;
        w.str(r.parent);
        w.str(r.title.empty() ? std::string("Print") : r.title);
        const auto settings = w.begin_array(8);
        if (!r.printer.empty()) {
            key(w, "printer");
            w.variant_str(r.printer);
        }
        key(w, "n-copies");
        w.variant_str(std::to_string(r.initial.copies == 0 ? 1U : r.initial.copies));
        key(w, "orientation");
        w.variant_str((r.initial.flags & MV_PRINT_LANDSCAPE) != 0U ? "landscape" : "portrait");
        w.end_array(settings);
        const auto setup = w.begin_array(8);
        w.end_array(setup);
        const auto opts = w.begin_array(8);
        key(w, "handle_token");
        w.variant_str(token);
        key(w, "modal");
        w.variant_bool(true);
        w.end_array(opts);
        m.signature = "ssa{sv}a{sv}a{sv}";
        m.body = std::move(w.bytes());
        bus->call(std::move(m),
                  [bus, match, finished, handle, on_response, done](const Message &reply) {
                      if (reply.is_error()) {
                          if (*finished) {
                              return;
                          }
                          *finished = true;
                          bus->remove_match(*match);
                          DialogAnswer a;
                          const std::string &e = reply.error_name;
                          a.status = e.find("ServiceUnknown") != std::string::npos ||
                                             e.find("UnknownMethod") != std::string::npos ||
                                             e.find("UnknownInterface") != std::string::npos ||
                                             e.find("NameHasNoOwner") != std::string::npos ||
                                             e.find("Disconnected") != std::string::npos
                                         ? MV_ERROR_UNSUPPORTED
                                         : MV_ERROR_PLATFORM;
                          done(a);
                          return;
                      }
                      std::vector<Value> a;
                      if (reply.args(a) && !a.empty() && a[0].s != handle && !*finished) {
                          bus->remove_match(*match);
                          *match = bus->add_match("", a[0].s, "org.freedesktop.portal.Request", "Response", "",
                                                  on_response);
                      }
                  },
                  15000);
    });
}

std::string parent_handle(mv_window *parent) {
    if (parent == nullptr) {
        return std::string();
    }
    mv_surface_desc s{};
    s.struct_size = sizeof(s);
    if (mv_window_get_surface(parent, &s) != MV_OK || s.kind != MV_SURFACE_X11) {
        return std::string();
    }
    char buf[32];
    std::snprintf(buf, sizeof(buf), "x11:%lx", static_cast<unsigned long>(reinterpret_cast<uintptr_t>(s.native_window)));
    return buf;
}

#elif defined(_WIN32)

std::wstring wide(const std::string &s) {
    if (s.empty()) {
        return std::wstring();
    }
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(std::max(n, 0)), L'\0');
    if (n > 0) {
        MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    }
    return out;
}

std::string narrow(const wchar_t *w) {
    if (w == nullptr) {
        return std::string();
    }
    return utf16_to_utf8(reinterpret_cast<const char16_t *>(w), std::wcslen(w));
}

std::wstring default_printer() {
    DWORD n = 0;
    GetDefaultPrinterW(nullptr, &n);
    if (n == 0) {
        return std::wstring();
    }
    std::wstring name(n, L'\0');
    if (!GetDefaultPrinterW(name.data(), &n)) {
        return std::wstring();
    }
    name.resize(std::wcslen(name.c_str()));
    return name;
}

// The printer's DEVMODE with paper, orientation, copies and color applied.
std::vector<uint8_t> devmode_for(const std::wstring &printer, const mv_print_job &job) {
    HANDLE h = nullptr;
    std::vector<uint8_t> dm;
    if (!OpenPrinterW(const_cast<wchar_t *>(printer.c_str()), &h, nullptr)) {
        return dm;
    }
    const LONG size = DocumentPropertiesW(nullptr, h, const_cast<wchar_t *>(printer.c_str()), nullptr, nullptr, 0);
    if (size > 0) {
        dm.resize(static_cast<size_t>(size));
        auto *d = reinterpret_cast<DEVMODEW *>(dm.data());
        if (DocumentPropertiesW(nullptr, h, const_cast<wchar_t *>(printer.c_str()), d, nullptr, DM_OUT_BUFFER) ==
            IDOK) {
            const bool landscape = job.size.width_mm > job.size.height_mm;
            d->dmFields |= DM_ORIENTATION | DM_COPIES | DM_PAPERWIDTH | DM_PAPERLENGTH | DM_COLOR;
            d->dmOrientation = static_cast<short>(landscape ? DMORIENT_LANDSCAPE : DMORIENT_PORTRAIT);
            d->dmCopies = static_cast<short>(std::min<uint32_t>(job.copies, 999));
            const float pw = landscape ? job.size.height_mm : job.size.width_mm;
            const float pl = landscape ? job.size.width_mm : job.size.height_mm;
            d->dmPaperWidth = static_cast<short>(std::lround(pw * 10.0f));
            d->dmPaperLength = static_cast<short>(std::lround(pl * 10.0f));
            d->dmColor = static_cast<short>((job.flags & MV_PRINT_GRAYSCALE) != 0U ? DMCOLOR_MONOCHROME : DMCOLOR_COLOR);
            DocumentPropertiesW(nullptr, h, const_cast<wchar_t *>(printer.c_str()), d, d, DM_IN_BUFFER | DM_OUT_BUFFER);
        } else {
            dm.clear();
        }
    }
    ClosePrinter(h);
    return dm;
}

Outcome platform_print(const mv_print_job &job) {
    Outcome o;
    const std::wstring printer = job.printer.empty() ? default_printer() : wide(job.printer);
    if (printer.empty()) {
        o.status = MV_ERROR_NOT_FOUND;
        o.detail = "no printer";
        return o;
    }
    std::vector<uint8_t> dm = devmode_for(printer, job);
    HDC dc = CreateDCW(L"WINSPOOL", printer.c_str(), nullptr,
                       dm.empty() ? nullptr : reinterpret_cast<const DEVMODEW *>(dm.data()));
    if (dc == nullptr) {
        o.status = MV_ERROR_NOT_FOUND;
        o.detail = "cannot open the printer";
        return o;
    }
    const std::wstring title = wide(job.title.empty() ? std::string("Document") : job.title);
    DOCINFOW di{};
    di.cbSize = sizeof(di);
    di.lpszDocName = title.c_str();
    if (StartDocW(dc, &di) <= 0) {
        DeleteDC(dc);
        o.status = GetLastError() == ERROR_CANCELLED ? MV_ERROR_CANCELLED : MV_ERROR_PLATFORM;
        o.detail = "StartDoc failed";
        return o;
    }
    const int phys_w = GetDeviceCaps(dc, PHYSICALWIDTH);
    const int phys_h = GetDeviceCaps(dc, PHYSICALHEIGHT);
    const int off_x = GetDeviceCaps(dc, PHYSICALOFFSETX);
    const int off_y = GetDeviceCaps(dc, PHYSICALOFFSETY);
    const int dpi_x = GetDeviceCaps(dc, LOGPIXELSX);
    const int dpi_y = GetDeviceCaps(dc, LOGPIXELSY);
    SetStretchBltMode(dc, HALFTONE);
    SetBrushOrgEx(dc, 0, 0, nullptr);
    bool ok = true;
    std::vector<uint8_t> bgr;
    for (const mv_print_job::Page &p : job.pages) {
        if (StartPage(dc) <= 0) {
            ok = false;
            break;
        }
        const size_t row = (static_cast<size_t>(p.width) * 3 + 3) & ~static_cast<size_t>(3);
        bgr.assign(row * static_cast<size_t>(p.height), 255);
        for (int32_t y = 0; y < p.height; ++y) {
            const uint8_t *src = &p.rgb[static_cast<size_t>(y) * static_cast<size_t>(p.width) * 3];
            uint8_t *dst = &bgr[static_cast<size_t>(y) * row];
            for (int32_t x = 0; x < p.width; ++x) {
                dst[x * 3 + 0] = src[x * 3 + 2];
                dst[x * 3 + 1] = src[x * 3 + 1];
                dst[x * 3 + 2] = src[x * 3 + 0];
            }
        }
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = p.width;
        bi.bmiHeader.biHeight = -p.height; // top-down
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 24;
        bi.bmiHeader.biCompression = BI_RGB;
        const int dw = static_cast<int>(std::lround(p.width * static_cast<double>(dpi_x) / job.size.dpi));
        const int dh = static_cast<int>(std::lround(p.height * static_cast<double>(dpi_y) / job.size.dpi));
        const int dx = (phys_w - dw) / 2 - off_x;
        const int dy = (phys_h - dh) / 2 - off_y;
        StretchDIBits(dc, dx, dy, dw, dh, 0, 0, p.width, p.height, bgr.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
        if (EndPage(dc) <= 0) {
            ok = false;
            break;
        }
    }
    if (ok) {
        EndDoc(dc);
    } else {
        AbortDoc(dc);
    }
    DeleteDC(dc);
    o.status = ok ? MV_OK : MV_ERROR_PLATFORM;
    o.detail = ok ? "sent to " + narrow(printer.c_str()) + " (GDI)" : std::string("printing failed");
    return o;
}

mv_result platform_enumerate(mv_printer_fn fn, void *userdata) {
    DWORD needed = 0;
    DWORD count = 0;
    const DWORD flags = PRINTER_ENUM_LOCAL | PRINTER_ENUM_CONNECTIONS;
    EnumPrintersW(flags, nullptr, 4, nullptr, 0, &needed, &count);
    std::vector<uint8_t> buf(std::max<DWORD>(needed, 1));
    if (needed > 0 && !EnumPrintersW(flags, nullptr, 4, buf.data(), needed, &needed, &count)) {
        return MV_ERROR_PLATFORM;
    }
    const std::string def = narrow(default_printer().c_str());
    const auto *info = reinterpret_cast<const PRINTER_INFO_4W *>(buf.data());
    std::vector<std::string> names;
    for (DWORD i = 0; i < count && needed > 0; ++i) {
        names.push_back(narrow(info[i].pPrinterName));
    }
    std::stable_partition(names.begin(), names.end(), [&](const std::string &n) { return n == def; });
    for (const std::string &n : names) {
        fn(n.c_str(), n == def, userdata);
    }
    return MV_OK;
}

#else

Outcome platform_print(const mv_print_job &) {
    Outcome o;
    o.status = MV_ERROR_UNSUPPORTED;
    o.detail = "no print system";
    return o;
}

mv_result platform_enumerate(mv_printer_fn, void *) { return MV_ERROR_UNSUPPORTED; }

#endif

} // namespace

} // namespace miyov::window::print

namespace pr = miyov::window::print;

extern "C" {

mv_result mv_print_enumerate_printers(mv_printer_fn callback, void *userdata) {
    if (callback == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (pr::backend_off()) {
        return MV_ERROR_UNSUPPORTED;
    }
    try {
        return pr::platform_enumerate(callback, userdata);
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
}

mv_result mv_print_page_pixels(const mv_print_job_desc *desc, mv_print_page_size *out_size) {
    mv_print_job_desc given;
    if (!miyov::abi::read(desc, given)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    desc = &given;
    if (out_size == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    return pr::page_size_of(*desc, *out_size);
}

mv_result mv_print_job_create(const mv_print_job_desc *desc, mv_print_job **out_job) {
    if (out_job != nullptr) {
        *out_job = nullptr;
    }
    mv_print_job_desc given;
    if (!miyov::abi::read(desc, given)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    desc = &given;
    if (out_job == nullptr ||
        desc->copies > 999) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    try {
        auto job = std::make_unique<mv_print_job>();
        const mv_result r = pr::page_size_of(*desc, job->size);
        if (r != MV_OK) {
            return r;
        }
        job->title = desc->title != nullptr ? desc->title : "";
        job->printer = desc->printer != nullptr ? desc->printer : "";
        job->output_file = desc->output_file != nullptr ? desc->output_file : "";
        job->copies = desc->copies == 0 ? 1U : desc->copies;
        job->flags = desc->flags;
        *out_job = job.release();
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    return MV_OK;
}

mv_result mv_print_job_add_page(mv_print_job *job, const void *rgba, int32_t width, int32_t height, int32_t stride) {
    if (job == nullptr || rgba == nullptr || width <= 0 || height <= 0 || width > 20000 || height > 20000 ||
        stride < width * 4) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    try {
        mv_print_job::Page p;
        p.width = width;
        p.height = height;
        p.rgb.resize(static_cast<size_t>(width) * static_cast<size_t>(height) * 3);
        const auto *src = static_cast<const uint8_t *>(rgba);
        for (int32_t y = 0; y < height; ++y) {
            const uint8_t *row = src + static_cast<size_t>(y) * static_cast<size_t>(stride);
            uint8_t *dst = &p.rgb[static_cast<size_t>(y) * static_cast<size_t>(width) * 3];
            for (int32_t x = 0; x < width; ++x) {
                const uint32_t a = row[x * 4 + 3];
                for (int c = 0; c < 3; ++c) {
                    // Straight alpha over white paper.
                    dst[x * 3 + c] = static_cast<uint8_t>((row[x * 4 + c] * a + 255U * (255U - a) + 127U) / 255U);
                }
            }
        }
        job->pages.push_back(std::move(p));
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    return MV_OK;
}

uint32_t mv_print_job_page_count(const mv_print_job *job) {
    return job != nullptr ? static_cast<uint32_t>(job->pages.size()) : 0U;
}

mv_result mv_print_job_submit(mv_print_job *job, mv_print_done_fn done, void *userdata) {
    if (job == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    std::unique_ptr<mv_print_job> owned(job);
    if (owned->pages.empty()) {
        return MV_ERROR_INVALID_STATE;
    }
    if (owned->output_file.empty() && pr::backend_off()) {
        return MV_ERROR_UNSUPPORTED;
    }
    try {
        std::thread([j = std::shared_ptr<mv_print_job>(std::move(owned)), done, userdata] {
            pr::Outcome o;
            if (!j->output_file.empty()) {
                o.status = pr::write_pdf(*j, j->output_file);
                o.detail = pr::base_name(j->output_file) + ": " + std::to_string(j->pages.size()) +
                           (j->pages.size() == 1 ? " page" : " pages");
                if (o.status != MV_OK) {
                    o.detail = pr::base_name(j->output_file) + ": could not write";
                }
            } else {
                o = pr::platform_print(*j);
            }
            if (done != nullptr) {
                miyov::window::post_ui([o, done, userdata] { done(o.status, o.detail.c_str(), userdata); });
            }
        }).detach();
    } catch (const std::exception &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    return MV_OK;
}

void mv_print_job_destroy(mv_print_job *job) { delete job; }

mv_result mv_print_job_write_pdf(const mv_print_job *job, const char *path_utf8) {
    if (job == nullptr || path_utf8 == nullptr || path_utf8[0] == '\0') {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (job->pages.empty()) {
        return MV_ERROR_INVALID_STATE;
    }
    return pr::write_pdf(*job, path_utf8);
}

mv_result mv_print_dialog_show(const mv_print_dialog_desc *desc, mv_print_dialog_fn callback, void *userdata) {
    mv_print_dialog_desc given;
    if (!miyov::abi::read(desc, given)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    desc = &given;
    if (callback == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    // The answer, applied to a copy of the initial settings on the UI thread.
    struct Answer {
        mv_result status = MV_ERROR_UNSUPPORTED;
        std::string printer;
        uint32_t copies = 1;
        bool landscape = false;
        uint32_t first = 0;
        uint32_t last = 0;
    };
    mv_print_job_desc initial{};
    initial.struct_size = sizeof(initial);
    if (desc->initial != nullptr && !miyov::abi::read(desc->initial, initial)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    const std::string title = desc->title != nullptr ? desc->title : "";
    const std::string printer0 = initial.printer != nullptr ? initial.printer : "";
    const std::string output0 = initial.output_file != nullptr ? initial.output_file : "";
    const std::string jtitle0 = initial.title != nullptr ? initial.title : "";
    auto deliver = [callback, userdata, initial, printer0, output0, jtitle0](Answer a) {
        miyov::window::post_ui([callback, userdata, initial, printer0, output0, jtitle0, a] {
            mv_print_job_desc d = initial;
            d.title = jtitle0.empty() ? nullptr : jtitle0.c_str();
            d.output_file = output0.empty() ? nullptr : output0.c_str();
            d.printer = a.status == MV_OK ? (a.printer.empty() ? nullptr : a.printer.c_str())
                                          : (printer0.empty() ? nullptr : printer0.c_str());
            if (a.status == MV_OK) {
                d.copies = a.copies;
                d.flags = a.landscape ? (d.flags | MV_PRINT_LANDSCAPE) : (d.flags & ~static_cast<uint32_t>(MV_PRINT_LANDSCAPE));
            }
            callback(a.status, &d, a.first, a.last, userdata);
        });
    };
    if (pr::backend_off()) {
        deliver(Answer{});
        return MV_OK;
    }
#if defined(__linux__)
    pr::DialogRequest r;
    r.parent = pr::parent_handle(desc->parent);
    r.title = title;
    r.page_count = desc->page_count;
    r.initial = initial;
    r.printer = printer0;
    pr::portal_dialog(std::move(r), [deliver](pr::DialogAnswer da) {
        Answer a;
        a.status = da.status;
        a.printer = da.printer;
        a.copies = da.copies;
        a.landscape = da.landscape;
        a.first = da.first;
        a.last = da.last;
        deliver(a);
    });
    return MV_OK;
#elif defined(_WIN32)
    HWND owner = nullptr;
    if (desc->parent != nullptr) {
        mv_surface_desc s{};
        s.struct_size = sizeof(s);
        if (mv_window_get_surface(desc->parent, &s) == MV_OK && s.kind == MV_SURFACE_WIN32) {
            owner = static_cast<HWND>(s.native_window);
        }
    }
    const uint32_t pages = desc->page_count;
    const bool landscape0 = (initial.flags & MV_PRINT_LANDSCAPE) != 0U;
    const uint32_t copies0 = initial.copies == 0 ? 1U : initial.copies;
    try {
        std::thread([owner, pages, landscape0, copies0, printer0, deliver] {
            const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            HWND own = owner;
            HWND temp = nullptr;
            if (own == nullptr) {
                temp = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                                       GetModuleHandleW(nullptr), nullptr);
                own = temp;
            }
            PRINTPAGERANGE range{1, std::max<uint32_t>(pages, 1)};
            PRINTDLGEXW pd{};
            pd.lStructSize = sizeof(pd);
            pd.hwndOwner = own;
            pd.Flags = PD_NOSELECTION | PD_NOCURRENTPAGE | PD_USEDEVMODECOPIESANDCOLLATE;
            pd.nPageRanges = 1;
            pd.nMaxPageRanges = 1;
            pd.lpPageRanges = &range;
            pd.nMinPage = 1;
            pd.nMaxPage = std::max<uint32_t>(pages, 1);
            pd.nCopies = copies0;
            pd.nStartPage = START_PAGE_GENERAL;
            // Start from the requested printer and orientation.
            const std::wstring wprinter = printer0.empty() ? pr::default_printer() : pr::wide(printer0);
            if (!wprinter.empty()) {
                const size_t bytes = sizeof(DEVNAMES) + (wprinter.size() + 3) * sizeof(wchar_t);
                pd.hDevNames = GlobalAlloc(GHND, bytes);
                if (pd.hDevNames != nullptr) {
                    auto *dn = static_cast<DEVNAMES *>(GlobalLock(pd.hDevNames));
                    dn->wDriverOffset = sizeof(DEVNAMES) / sizeof(wchar_t);
                    dn->wDeviceOffset = dn->wDriverOffset + 1;
                    dn->wOutputOffset = static_cast<WORD>(dn->wDeviceOffset + wprinter.size() + 1);
                    auto *chars = reinterpret_cast<wchar_t *>(dn);
                    chars[dn->wDriverOffset] = L'\0';
                    std::wmemcpy(chars + dn->wDeviceOffset, wprinter.c_str(), wprinter.size() + 1);
                    chars[dn->wOutputOffset] = L'\0';
                    GlobalUnlock(pd.hDevNames);
                }
                pd.hDevMode = GlobalAlloc(GHND, sizeof(DEVMODEW));
                if (pd.hDevMode != nullptr) {
                    auto *dm = static_cast<DEVMODEW *>(GlobalLock(pd.hDevMode));
                    dm->dmSize = sizeof(DEVMODEW);
                    wcsncpy_s(dm->dmDeviceName, CCHDEVICENAME, wprinter.c_str(), _TRUNCATE);
                    dm->dmFields = DM_ORIENTATION | DM_COPIES;
                    dm->dmOrientation = static_cast<short>(landscape0 ? DMORIENT_LANDSCAPE : DMORIENT_PORTRAIT);
                    dm->dmCopies = static_cast<short>(copies0);
                    GlobalUnlock(pd.hDevMode);
                }
            }
            Answer a;
            const HRESULT r = PrintDlgExW(&pd);
            if (FAILED(r)) {
                a.status = MV_ERROR_PLATFORM;
            } else if (pd.dwResultAction == PD_RESULT_PRINT) {
                a.status = MV_OK;
                if (pd.hDevNames != nullptr) {
                    const auto *dn = static_cast<const DEVNAMES *>(GlobalLock(pd.hDevNames));
                    a.printer = pr::narrow(reinterpret_cast<const wchar_t *>(dn) + dn->wDeviceOffset);
                    GlobalUnlock(pd.hDevNames);
                }
                a.copies = 1;
                if (pd.hDevMode != nullptr) {
                    const auto *dm = static_cast<const DEVMODEW *>(GlobalLock(pd.hDevMode));
                    a.copies = static_cast<uint32_t>(std::max<short>(dm->dmCopies, 1));
                    a.landscape = dm->dmOrientation == DMORIENT_LANDSCAPE;
                    GlobalUnlock(pd.hDevMode);
                }
                if ((pd.Flags & PD_PAGENUMS) != 0U) {
                    a.first = range.nFromPage;
                    a.last = range.nToPage;
                }
            } else {
                a.status = MV_ERROR_CANCELLED;
            }
            if (pd.hDevMode != nullptr) {
                GlobalFree(pd.hDevMode);
            }
            if (pd.hDevNames != nullptr) {
                GlobalFree(pd.hDevNames);
            }
            if (temp != nullptr) {
                DestroyWindow(temp);
            }
            if (SUCCEEDED(hr)) {
                CoUninitialize();
            }
            deliver(a);
        }).detach();
    } catch (const std::exception &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    return MV_OK;
#else
    (void)title;
    deliver(Answer{});
    return MV_OK;
#endif
}

} // extern "C"
