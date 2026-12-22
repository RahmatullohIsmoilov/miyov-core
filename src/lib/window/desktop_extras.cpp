// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-window, Phase 6 desktop services (see miyov/desktop.h):
//
//   Appearance    the accent color, light / dark preference and "reduce
//                 motion" setting, read through desktop_win32.cpp /
//                 desktop_linux.cpp, cached, and re-read when the desktop
//                 says it changed. Watchers are called on the UI thread.
//   Links         mv_desktop_open_url: checks the URL, then hands it to the
//                 platform (ShellExecuteW / portal OpenURI, xdg-open).
//   File watching one helper thread per process, started with the first
//                 watch and joined with the last: inotify on Linux, an I/O
//                 completion port over ReadDirectoryChangesW on Windows. It
//                 sleeps in the kernel with no timeout while nothing
//                 changes, and only after a change waits 100 ms to coalesce
//                 a burst of writes into one callback.

#include "desktop_impl.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <new>
#include <thread>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__linux__)
#include <fcntl.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace miyov::window::desktop {

namespace {

// ---- appearance ----------------------------------------------------------------------

struct AppearanceWatch {
    mv_appearance_fn fn = nullptr;
    void *userdata = nullptr;
};

struct AppearanceState { // UI thread
    bool read = false;
    mv_appearance current{};
    bool simulated = false;
    mv_appearance simulation{};
    std::map<uint32_t, AppearanceWatch> watches;
    uint32_t next_id = 1;
};

AppearanceState &appearance_state() {
    static AppearanceState s;
    return s;
}

bool appearance_off() {
    const std::string v = miyov::window::get_env("MIYOV_APPEARANCE");
    return v == "off" || v == "0" || v == "none";
}

mv_appearance empty_appearance() {
    mv_appearance a{};
    a.struct_size = sizeof(mv_appearance);
    return a;
}

mv_appearance read_now() {
    mv_appearance a = empty_appearance();
    if (!appearance_off()) {
        platform_read_appearance(a);
    }
    a.struct_size = sizeof(mv_appearance);
    return a;
}

bool same(const mv_appearance &a, const mv_appearance &b) {
    return a.has_accent == b.has_accent &&
           (!a.has_accent || (a.accent.r == b.accent.r && a.accent.g == b.accent.g && a.accent.b == b.accent.b)) &&
           a.color_scheme == b.color_scheme && a.reduced_motion == b.reduced_motion;
}

const mv_appearance &effective() {
    AppearanceState &s = appearance_state();
    if (s.simulated) {
        return s.simulation;
    }
    if (!s.read) {
        s.current = read_now();
        s.read = true;
    }
    return s.current;
}

void notify_watchers(const mv_appearance &a) {
    AppearanceState &s = appearance_state();
    const std::map<uint32_t, AppearanceWatch> copy = s.watches;
    for (const auto &[id, w] : copy) {
        if (s.watches.count(id) != 0U && w.fn != nullptr) {
            w.fn(&a, w.userdata);
        }
    }
}

// ---- URLs ------------------------------------------------------------------------------

bool url_ok(const std::string &url) {
    if (url.empty() || url.size() > 8192) {
        return false;
    }
    for (const char c : url) {
        const auto u = static_cast<unsigned char>(c);
        if (u < 0x20 || u == 0x7F) {
            return false;
        }
    }
    const size_t colon = url.find(':');
    if (colon == std::string::npos) {
        return false;
    }
    std::string scheme = url.substr(0, colon);
    for (char &c : scheme) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    if (scheme == "http" || scheme == "https" || scheme == "file") {
        return url.compare(colon, 3, "://") == 0 && url.size() > colon + 3;
    }
    return scheme == "mailto" && url.size() > colon + 1;
}

// ---- file watching ---------------------------------------------------------------------

struct FileWatch {
    std::string path;      // as given (reported to the callback)
    std::string folder;    // the folder watched
    std::string file;      // "" = the whole folder
    mv_file_watch_fn fn = nullptr;
    void *userdata = nullptr;
};

using Clock = std::chrono::steady_clock;
constexpr auto kCoalesce = std::chrono::milliseconds(100);

struct WatchState {
    std::mutex mutex;
    std::map<uint32_t, FileWatch> watches; // guarded by mutex
    std::map<uint32_t, Clock::time_point> due; // pending callbacks (helper thread)
    uint32_t next_id = 1;
    std::thread thread;
    bool stop = false;
#if defined(__linux__)
    int inotify_fd = -1;
    int wake_fd = -1;
    std::map<std::string, int> folder_wd; // folder -> watch descriptor
    std::map<int, std::string> wd_folder;
#elif defined(_WIN32)
    HANDLE port = nullptr;
    struct Folder {
        HANDLE handle = INVALID_HANDLE_VALUE;
        OVERLAPPED overlapped{};
        alignas(DWORD) char buffer[16384];
        std::wstring path;
        bool pending = false;
    };
    std::map<std::string, std::unique_ptr<Folder>> folders;
#endif
};

// Never destroyed: the helper thread may outlive static destruction at exit
// (it holds no resources the OS does not reclaim).
WatchState &watch_state() {
    static WatchState *s = new WatchState();
    return *s;
}

void deliver(uint32_t id) {
    post_ui([id] {
        WatchState &s = watch_state();
        FileWatch w;
        {
            std::lock_guard<std::mutex> lock(s.mutex);
            const auto it = s.watches.find(id);
            if (it == s.watches.end()) {
                return;
            }
            w = it->second;
        }
        if (w.fn != nullptr) {
            w.fn(w.path.c_str(), w.userdata);
        }
    });
}

// Mark the watches of `folder` (and of `name` in it) as changed.
void touched(WatchState &s, const std::string &folder, const std::string &name) {
    const Clock::time_point when = Clock::now() + kCoalesce;
    for (const auto &[id, w] : s.watches) {
        if (w.folder == folder && (w.file.empty() || w.file == name)) {
            if (s.due.count(id) == 0U) {
                s.due[id] = when;
            }
        }
    }
}

void touched_all(WatchState &s, const std::string &folder) {
    const Clock::time_point when = Clock::now() + kCoalesce;
    for (const auto &[id, w] : s.watches) {
        if (w.folder == folder && s.due.count(id) == 0U) {
            s.due[id] = when;
        }
    }
}

// Deliver what is due; the time until the next one (or -1).
int flush_due(WatchState &s) {
    const Clock::time_point now = Clock::now();
    int wait = -1;
    for (auto it = s.due.begin(); it != s.due.end();) {
        if (it->second <= now) {
            if (s.watches.count(it->first) != 0U) {
                deliver(it->first);
            }
            it = s.due.erase(it);
        } else {
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(it->second - now).count() + 1;
            wait = wait < 0 ? static_cast<int>(ms) : std::min(wait, static_cast<int>(ms));
            ++it;
        }
    }
    return wait;
}

std::string parent_of(const std::string &path, std::string &name) {
#if defined(_WIN32)
    const size_t slash = path.find_last_of("\\/");
#else
    const size_t slash = path.find_last_of('/');
#endif
    if (slash == std::string::npos) {
        name = path;
        return ".";
    }
    name = path.substr(slash + 1);
    return slash == 0 ? path.substr(0, 1) : path.substr(0, slash);
}

#if defined(__linux__)

constexpr uint32_t kMask = IN_CLOSE_WRITE | IN_MOVED_TO | IN_MOVED_FROM | IN_CREATE | IN_DELETE | IN_MODIFY |
                           IN_ATTRIB | IN_DELETE_SELF | IN_MOVE_SELF;

void wake(WatchState &s) {
    const uint64_t one = 1;
    if (s.wake_fd >= 0) {
        const ssize_t n = write(s.wake_fd, &one, sizeof(one));
        (void)n;
    }
}

void helper_loop(WatchState &s) {
    alignas(inotify_event) char buf[8192];
    int timeout = -1;
    for (;;) {
        pollfd fds[2] = {{s.inotify_fd, POLLIN, 0}, {s.wake_fd, POLLIN, 0}};
        const int r = poll(fds, 2, timeout);
        std::lock_guard<std::mutex> lock(s.mutex);
        if (s.stop) {
            return;
        }
        if (r > 0 && (fds[1].revents & POLLIN) != 0) {
            uint64_t v = 0;
            const ssize_t n = read(s.wake_fd, &v, sizeof(v));
            (void)n;
        }
        if (r > 0 && (fds[0].revents & POLLIN) != 0) {
            for (;;) {
                const ssize_t n = read(s.inotify_fd, buf, sizeof(buf));
                if (n <= 0) {
                    break;
                }
                for (ssize_t off = 0; off < n;) {
                    const auto *ev = reinterpret_cast<const inotify_event *>(buf + off);
                    const auto it = s.wd_folder.find(ev->wd);
                    if ((ev->mask & IN_Q_OVERFLOW) != 0U) {
                        for (const auto &[wd, folder] : s.wd_folder) {
                            touched_all(s, folder); // events were lost
                        }
                    } else if (it != s.wd_folder.end()) {
                        touched(s, it->second, ev->len > 0 ? std::string(ev->name) : std::string());
                    }
                    off += static_cast<ssize_t>(sizeof(inotify_event) + ev->len);
                }
            }
        }
        timeout = flush_due(s);
    }
}

mv_result add_folder(WatchState &s, const std::string &folder) {
    if (s.folder_wd.count(folder) != 0U) {
        return MV_OK;
    }
    if (s.inotify_fd < 0) {
        s.inotify_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
        s.wake_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
        if (s.inotify_fd < 0 || s.wake_fd < 0) {
            return MV_ERROR_UNSUPPORTED;
        }
    }
    const int wd = inotify_add_watch(s.inotify_fd, folder.c_str(), kMask);
    if (wd < 0) {
        return MV_ERROR_NOT_FOUND;
    }
    s.folder_wd[folder] = wd;
    s.wd_folder[wd] = folder;
    return MV_OK;
}

void drop_folder(WatchState &s, const std::string &folder) {
    const auto it = s.folder_wd.find(folder);
    if (it != s.folder_wd.end()) {
        inotify_rm_watch(s.inotify_fd, it->second);
        s.wd_folder.erase(it->second);
        s.folder_wd.erase(it);
    }
}

void close_backend(WatchState &s) {
    if (s.inotify_fd >= 0) {
        close(s.inotify_fd);
        s.inotify_fd = -1;
    }
    if (s.wake_fd >= 0) {
        close(s.wake_fd);
        s.wake_fd = -1;
    }
    s.folder_wd.clear();
    s.wd_folder.clear();
}

bool is_folder(const std::string &path) {
    struct stat st{};
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

#elif defined(_WIN32)

constexpr ULONG_PTR kWakeKey = 0;

std::wstring to_wide(const std::string &utf8) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
    std::wstring out(static_cast<size_t>(std::max(n, 1)), L'\0');
    if (n > 0) {
        MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, out.data(), n);
    }
    out.resize(wcslen(out.c_str()));
    return out;
}

std::string lower_name(const std::wstring &w) {
    std::string out = utf16_to_utf8(reinterpret_cast<const char16_t *>(w.data()), w.size());
    for (char &c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

bool arm(WatchState::Folder &f) {
    std::memset(&f.overlapped, 0, sizeof(f.overlapped));
    f.pending = ReadDirectoryChangesW(f.handle, f.buffer, sizeof(f.buffer), FALSE,
                                      FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                                          FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE,
                                      nullptr, &f.overlapped, nullptr) != FALSE;
    return f.pending;
}

void wake(WatchState &s) {
    if (s.port != nullptr) {
        PostQueuedCompletionStatus(s.port, 0, kWakeKey, nullptr);
    }
}

void helper_loop(WatchState &s) {
    DWORD timeout = INFINITE;
    for (;;) {
        DWORD bytes = 0;
        ULONG_PTR key = 0;
        OVERLAPPED *ov = nullptr;
        const BOOL ok = GetQueuedCompletionStatus(s.port, &bytes, &key, &ov, timeout);
        std::lock_guard<std::mutex> lock(s.mutex);
        if (s.stop) {
            return;
        }
        if (ov != nullptr) {
            for (auto &[name, f] : s.folders) {
                if (&f->overlapped != ov) {
                    continue;
                }
                f->pending = false;
                if (ok != FALSE && bytes > 0) {
                    for (size_t off = 0;;) {
                        const auto *info = reinterpret_cast<const FILE_NOTIFY_INFORMATION *>(f->buffer + off);
                        const std::wstring file(info->FileName, info->FileNameLength / sizeof(wchar_t));
                        touched(s, name, lower_name(file));
                        if (info->NextEntryOffset == 0) {
                            break;
                        }
                        off += info->NextEntryOffset;
                    }
                } else if (ok != FALSE) {
                    touched_all(s, name); // the buffer overflowed: anything may have changed
                }
                if (f->handle != INVALID_HANDLE_VALUE) {
                    arm(*f);
                }
                break;
            }
            // Folders dropped while their read was pending end here.
            for (auto it = s.folders.begin(); it != s.folders.end();) {
                if (it->second->handle == INVALID_HANDLE_VALUE && !it->second->pending) {
                    it = s.folders.erase(it);
                } else {
                    ++it;
                }
            }
        }
        const int wait = flush_due(s);
        timeout = wait < 0 ? INFINITE : static_cast<DWORD>(wait);
    }
}

mv_result add_folder(WatchState &s, const std::string &folder) {
    const auto existing = s.folders.find(folder);
    if (existing != s.folders.end() && existing->second->handle != INVALID_HANDLE_VALUE) {
        return MV_OK;
    }
    if (s.port == nullptr) {
        s.port = CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1);
        if (s.port == nullptr) {
            return MV_ERROR_UNSUPPORTED;
        }
    }
    auto f = std::make_unique<WatchState::Folder>();
    f->path = to_wide(folder);
    f->handle = CreateFileW(f->path.c_str(), FILE_LIST_DIRECTORY,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
    if (f->handle == INVALID_HANDLE_VALUE) {
        return MV_ERROR_NOT_FOUND;
    }
    if (CreateIoCompletionPort(f->handle, s.port, 1, 0) == nullptr || !arm(*f)) {
        CloseHandle(f->handle);
        return MV_ERROR_UNSUPPORTED;
    }
    if (existing != s.folders.end()) {
        // An old entry still waits for its cancelled read: keep it apart.
        std::unique_ptr<WatchState::Folder> old = std::move(existing->second);
        s.folders.erase(existing);
        s.folders.emplace(folder + "\x01" + std::to_string(reinterpret_cast<uintptr_t>(old.get())), std::move(old));
    }
    s.folders[folder] = std::move(f);
    return MV_OK;
}

void drop_folder(WatchState &s, const std::string &folder) {
    const auto it = s.folders.find(folder);
    if (it == s.folders.end()) {
        return;
    }
    WatchState::Folder &f = *it->second;
    if (f.handle != INVALID_HANDLE_VALUE) {
        CancelIoEx(f.handle, &f.overlapped);
        CloseHandle(f.handle);
        f.handle = INVALID_HANDLE_VALUE;
    }
    if (!f.pending) {
        s.folders.erase(it);
    }
}

void close_backend(WatchState &s) {
    for (auto &[name, f] : s.folders) {
        if (f->handle != INVALID_HANDLE_VALUE) {
            CancelIoEx(f->handle, &f->overlapped);
            CloseHandle(f->handle);
            f->handle = INVALID_HANDLE_VALUE;
        }
    }
    // The kernel writes into a read's buffer until its completion arrives:
    // wait for the cancelled reads before freeing the buffers.
    auto any_pending = [&s] {
        return std::any_of(s.folders.begin(), s.folders.end(), [](const auto &kv) { return kv.second->pending; });
    };
    while (s.port != nullptr && any_pending()) {
        DWORD bytes = 0;
        ULONG_PTR key = 0;
        OVERLAPPED *ov = nullptr;
        const BOOL ok = GetQueuedCompletionStatus(s.port, &bytes, &key, &ov, 1000);
        if (ov == nullptr) {
            if (ok == FALSE) {
                break; // timed out
            }
            continue; // a wake packet
        }
        for (auto &[name, f] : s.folders) {
            if (&f->overlapped == ov) {
                f->pending = false;
            }
        }
    }
    for (auto &[name, f] : s.folders) {
        if (f->pending) {
            (void)f.release(); // never completed: keep its buffer alive
        }
    }
    s.folders.clear();
    if (s.port != nullptr) {
        CloseHandle(s.port);
        s.port = nullptr;
    }
}

bool is_folder(const std::string &path) {
    const DWORD a = GetFileAttributesW(to_wide(path).c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

#endif

} // namespace

void appearance_changed() {
    post_ui([] {
        AppearanceState &s = appearance_state();
        if (!s.read) {
            return; // nobody asked yet: the first read sees the new values
        }
        const mv_appearance now = read_now();
        if (same(now, s.current)) {
            return;
        }
        s.current = now;
        if (!s.simulated) {
            notify_watchers(s.current);
        }
    });
}

} // namespace miyov::window::desktop

namespace dk = miyov::window::desktop;

extern "C" {

mv_result mv_desktop_get_appearance(mv_appearance *out_appearance) {
    if (out_appearance == nullptr || out_appearance->struct_size < sizeof(mv_appearance)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    *out_appearance = dk::effective();
    out_appearance->struct_size = sizeof(mv_appearance);
    return MV_OK;
}

mv_result mv_desktop_watch_appearance(mv_appearance_fn callback, void *userdata, uint32_t *out_watch_id) {
    if (out_watch_id != nullptr) {
        *out_watch_id = 0;
    }
    if (callback == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    dk::AppearanceState &s = dk::appearance_state();
    try {
        const uint32_t id = s.next_id++;
        s.watches[id] = dk::AppearanceWatch{callback, userdata};
        if (out_watch_id != nullptr) {
            *out_watch_id = id;
        }
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    (void)dk::effective(); // read once, so changes have a baseline
    if (!dk::appearance_off()) {
        dk::platform_watch_appearance();
    }
    return MV_OK;
}

mv_result mv_desktop_unwatch_appearance(uint32_t watch_id) {
    dk::AppearanceState &s = dk::appearance_state();
    return s.watches.erase(watch_id) != 0U ? MV_OK : MV_ERROR_NOT_FOUND;
}

mv_result mv_desktop_simulate_appearance(const mv_appearance *appearance) {
    if (appearance != nullptr && appearance->struct_size < sizeof(mv_appearance)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    dk::AppearanceState &s = dk::appearance_state();
    if (appearance != nullptr) {
        s.simulated = true;
        s.simulation = *appearance;
        s.simulation.struct_size = sizeof(mv_appearance);
        dk::notify_watchers(s.simulation);
    } else if (s.simulated) {
        s.simulated = false;
        dk::notify_watchers(dk::effective());
    }
    return MV_OK;
}

mv_result mv_desktop_open_url(const char *url_utf8) {
    if (url_utf8 == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    const std::string url = url_utf8;
    if (!dk::url_ok(url)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (const std::string log = miyov::window::get_env("MIYOV_OPEN_URL_LOG"); !log.empty()) {
#if defined(_MSC_VER)
        std::FILE *f = nullptr;
        if (fopen_s(&f, log.c_str(), "ab") != 0) {
            f = nullptr;
        }
#else
        std::FILE *f = std::fopen(log.c_str(), "ab");
#endif
        if (f == nullptr) {
            return MV_ERROR_UNKNOWN;
        }
        std::fprintf(f, "%s\n", url.c_str());
        std::fclose(f);
        return MV_OK;
    }
    return dk::platform_open_url(url);
}

mv_result mv_file_watch_add(const char *path_utf8, mv_file_watch_fn callback, void *userdata,
                            uint32_t *out_watch_id) {
    if (out_watch_id != nullptr) {
        *out_watch_id = 0;
    }
    if (path_utf8 == nullptr || path_utf8[0] == '\0' || callback == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
#if defined(__linux__) || defined(_WIN32)
    dk::WatchState &s = dk::watch_state();
    dk::FileWatch w;
    w.path = path_utf8;
    std::string trimmed = w.path;
    while (trimmed.size() > 1 && (trimmed.back() == '/' || trimmed.back() == '\\')) {
        trimmed.pop_back();
    }
    if (dk::is_folder(trimmed)) {
        w.folder = trimmed;
    } else {
        std::string name;
        w.folder = dk::parent_of(trimmed, name);
        if (!dk::is_folder(w.folder) || name.empty()) {
            return MV_ERROR_NOT_FOUND;
        }
#if defined(_WIN32)
        for (char &c : name) {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
#endif
        w.file = name;
    }
    w.fn = callback;
    w.userdata = userdata;
    std::lock_guard<std::mutex> lock(s.mutex);
    const mv_result r = dk::add_folder(s, w.folder);
    if (r != MV_OK) {
        if (s.watches.empty()) {
            dk::close_backend(s);
        }
        return r;
    }
    const uint32_t id = s.next_id++;
    try {
        s.watches[id] = std::move(w);
        if (!s.thread.joinable()) {
            s.stop = false;
            s.thread = std::thread([&s] { dk::helper_loop(s); });
        }
    } catch (const std::exception &) {
        s.watches.erase(id);
        return MV_ERROR_OUT_OF_MEMORY;
    }
    dk::wake(s);
    if (out_watch_id != nullptr) {
        *out_watch_id = id;
    }
    return MV_OK;
#else
    (void)userdata;
    return MV_ERROR_UNSUPPORTED;
#endif
}

mv_result mv_file_watch_remove(uint32_t watch_id) {
#if defined(__linux__) || defined(_WIN32)
    dk::WatchState &s = dk::watch_state();
    std::thread finished;
    {
        std::lock_guard<std::mutex> lock(s.mutex);
        const auto it = s.watches.find(watch_id);
        if (it == s.watches.end()) {
            return MV_ERROR_NOT_FOUND;
        }
        const std::string folder = it->second.folder;
        s.watches.erase(it);
        s.due.erase(watch_id);
        const bool used = std::any_of(s.watches.begin(), s.watches.end(),
                                      [&folder](const auto &kv) { return kv.second.folder == folder; });
        if (!used) {
            dk::drop_folder(s, folder);
        }
        if (s.watches.empty() && s.thread.joinable()) {
            s.stop = true;
            dk::wake(s);
            finished = std::move(s.thread);
        }
    }
    if (finished.joinable()) {
        finished.join();
        std::lock_guard<std::mutex> lock(s.mutex);
        if (s.watches.empty()) {
            dk::close_backend(s);
        }
    }
    return MV_OK;
#else
    (void)watch_id;
    return MV_ERROR_NOT_FOUND;
#endif
}

uint32_t mv_file_watch_count(void) {
#if defined(__linux__) || defined(_WIN32)
    dk::WatchState &s = dk::watch_state();
    std::lock_guard<std::mutex> lock(s.mutex);
    return static_cast<uint32_t>(s.watches.size());
#else
    return 0;
#endif
}

} // extern "C"
