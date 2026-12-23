// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Waits of the Windows event loops. Ordinary timeouts end on the system tick,
// up to 16 ms late. Short waits are frames of an animation: those use a
// high-resolution timer (Windows 10 1803 and newer), and nothing does while
// idle. Include it only in Windows code, after NOMINMAX is defined.

#ifndef MIYOV_WINDOW_WAIT_WIN32_HPP
#define MIYOV_WINDOW_WAIT_WIN32_HPP

#include <windows.h>

#include "window_impl.hpp"

namespace miyov::window {

class Win32Waiter {
  public:
    Win32Waiter() = default;
    Win32Waiter(const Win32Waiter &) = delete;
    Win32Waiter &operator=(const Win32Waiter &) = delete;
    ~Win32Waiter() {
        if (wake_event_ != nullptr) {
            CloseHandle(wake_event_);
        }
        if (frame_timer_ != nullptr) {
            CloseHandle(frame_timer_);
        }
    }

    bool create() {
        wake_event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        return wake_event_ != nullptr;
    }

    // Any thread: ends the current wait, or the next one.
    void wake() { SetEvent(wake_event_); }

    // Until wake(), the timeout or a message of this thread. Without a message
    // loop (messages = false) a message that nobody reads must not end it.
    void wait(uint64_t timeout_ns, bool messages) {
        const DWORD input = messages ? QS_ALLINPUT : 0;
        const DWORD flags = messages ? MWMO_INPUTAVAILABLE : 0;
        if (timeout_ns < 1000000000U && frame_timer() != nullptr) {
            LARGE_INTEGER due{};
            due.QuadPart = -static_cast<LONGLONG>(timeout_ns / 100U + 1U);
            if (SetWaitableTimer(frame_timer_, &due, 0, nullptr, nullptr, FALSE) != FALSE) {
                const HANDLE handles[2] = {wake_event_, frame_timer_};
                MsgWaitForMultipleObjectsEx(2, handles, INFINITE, input, flags);
                CancelWaitableTimer(frame_timer_);
                return;
            }
        }
        const DWORD timeout =
            timeout_ns > kLongestWaitNs ? INFINITE : static_cast<DWORD>((timeout_ns + 999999U) / 1000000U);
        MsgWaitForMultipleObjectsEx(1, &wake_event_, timeout, input, flags);
    }

  private:
    HANDLE frame_timer() {
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
        if (!frame_timer_tried_) {
            frame_timer_tried_ = true;
            frame_timer_ =
                CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        }
        return frame_timer_;
    }

    HANDLE wake_event_ = nullptr;
    HANDLE frame_timer_ = nullptr;
    bool frame_timer_tried_ = false;
};

} // namespace miyov::window

#endif // MIYOV_WINDOW_WAIT_WIN32_HPP
