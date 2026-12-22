// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-ui (Layer 2): reactive signals. A signal holds a number or a text;
// setting it notifies subscribers, recomputes computed signals that depend
// on it and updates bound widget properties, which schedule their own
// repaint (dirty rects) or relayout. Inside mv_app_batch_begin/end each
// changed signal notifies once, at the end.

#include <ui_internal.hpp>

#include <algorithm>
#include <cmath>
#include <new>

namespace miyov::ui {

namespace {

constexpr int kMaxNotifyDepth = 64; // breaks cycles between computed signals

void notify(mv_signal *s);

void flush_batch(App &app) {
    // Notifications can set more signals: loop until nothing is pending.
    while (!app.batch_pending.empty()) {
        std::vector<mv_signal *> pending;
        pending.swap(app.batch_pending);
        for (mv_signal *s : pending) {
            s->batch_pending = false;
        }
        for (mv_signal *s : pending) {
            // Destroyed meanwhile? Destroy removes it from batch_pending only
            // while it is still there, so check it is alive.
            const bool alive = std::any_of(app.signals.begin(), app.signals.end(),
                                           [s](const std::unique_ptr<mv_signal> &p) { return p.get() == s; });
            if (alive) {
                notify(s);
            }
        }
    }
}

void notify(mv_signal *s) {
    App &app = *s->app;
    if (app.batch_depth > 0) {
        if (!s->batch_pending) {
            try {
                app.batch_pending.push_back(s);
                s->batch_pending = true;
            } catch (const std::bad_alloc &) {
            }
        }
        return;
    }
    if (app.notify_depth >= kMaxNotifyDepth) {
        return;
    }
    ++app.notify_depth;
    // Copies: callbacks may subscribe, unbind or destroy.
    const std::vector<mv_signal::Binding> bound = s->bound;
    for (const mv_signal::Binding &b : bound) {
        if (b.widget != nullptr && b.widget->bindings[b.property] == s) {
            b.widget->apply_binding(b.property);
        }
    }
    const std::vector<mv_signal *> dependents = s->dependents;
    for (mv_signal *d : dependents) {
        if (d->compute != nullptr) {
            d->compute(d, d->compute_userdata);
        }
    }
    const std::vector<mv_signal::Subscriber> subs = s->subscribers;
    for (const mv_signal::Subscriber &sub : subs) {
        const bool still = std::any_of(s->subscribers.begin(), s->subscribers.end(),
                                       [&sub](const mv_signal::Subscriber &x) { return x.id == sub.id; });
        if (still && sub.fn != nullptr) {
            sub.fn(s, sub.userdata);
        }
    }
    --app.notify_depth;
}

mv_result create(App &app, uint32_t kind, mv_signal **out) {
    if (out == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    *out = nullptr;
    try {
        auto s = std::make_unique<mv_signal>();
        s->app = &app;
        s->kind = kind;
        *out = s.get();
        app.signals.push_back(std::move(s));
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    return MV_OK;
}

void detach(mv_signal *s) {
    for (mv_signal *d : s->deps) {
        d->dependents.erase(std::remove(d->dependents.begin(), d->dependents.end(), s), d->dependents.end());
    }
    // Computed signals that read `s` stop updating altogether (their compute
    // function may read `s`): they keep their last value.
    const std::vector<mv_signal *> dependents = s->dependents;
    for (mv_signal *d : dependents) {
        for (mv_signal *other : d->deps) {
            if (other != s) {
                other->dependents.erase(std::remove(other->dependents.begin(), other->dependents.end(), d),
                                        other->dependents.end());
            }
        }
        d->deps.clear();
        d->compute = nullptr;
    }
    s->dependents.clear();
    const std::vector<mv_signal::Binding> bound = s->bound;
    for (const mv_signal::Binding &b : bound) {
        if (b.widget != nullptr && b.widget->bindings[b.property] == s) {
            b.widget->bindings[b.property] = nullptr;
        }
    }
    s->bound.clear();
    App &app = *s->app;
    model_signal_gone(app, s);
    animations_signal_gone(app, s);
    app.batch_pending.erase(std::remove(app.batch_pending.begin(), app.batch_pending.end(), s),
                            app.batch_pending.end());
}

} // namespace

void signal_bind(mv_widget *w, uint32_t property, mv_signal *s) {
    signal_unbind(w, property);
    if (s == nullptr) {
        return;
    }
    try {
        s->bound.push_back(mv_signal::Binding{w, property, 0});
    } catch (const std::bad_alloc &) {
        return;
    }
    w->bindings[property] = s;
    w->apply_binding(property);
}

void signal_unbind(mv_widget *w, uint32_t property) {
    mv_signal *s = w->bindings[property];
    if (s == nullptr) {
        return;
    }
    s->bound.erase(std::remove_if(s->bound.begin(), s->bound.end(),
                                  [&](const mv_signal::Binding &b) { return b.widget == w && b.property == property; }),
                   s->bound.end());
    w->bindings[property] = nullptr;
}

void destroy_all_signals(App &app) {
    for (auto &s : app.signals) {
        s->bound.clear(); // widgets are gone or about to be
        s->deps.clear();
        s->dependents.clear();
    }
    app.signals.clear();
    app.batch_pending.clear();
}

} // namespace miyov::ui

using miyov::ui::App;

extern "C" {

mv_result mv_signal_create_number(mv_app *app, double initial, mv_signal **out_signal) {
    if (app == nullptr || !std::isfinite(initial)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    const mv_result r = miyov::ui::create(*app, MV_SIGNAL_NUMBER, out_signal);
    if (r == MV_OK) {
        (*out_signal)->number = initial;
    }
    return r;
}

mv_result mv_signal_create_text(mv_app *app, const char *initial_utf8, mv_signal **out_signal) {
    if (app == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    const mv_result r = miyov::ui::create(*app, MV_SIGNAL_TEXT, out_signal);
    if (r == MV_OK) {
        try {
            (*out_signal)->text = miyov::ui::utf8_copy(initial_utf8);
        } catch (const std::bad_alloc &) {
            mv_signal_destroy(*out_signal);
            *out_signal = nullptr;
            return MV_ERROR_OUT_OF_MEMORY;
        }
    }
    return r;
}

mv_result mv_signal_create_computed(mv_app *app, uint32_t kind, mv_signal *const *deps, size_t dep_count,
                                    mv_signal_compute_fn compute, void *userdata, mv_signal **out_signal) {
    if (app == nullptr || compute == nullptr || kind > MV_SIGNAL_TEXT || (dep_count > 0 && deps == nullptr)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < dep_count; ++i) {
        if (deps[i] == nullptr || deps[i]->app != app) {
            return MV_ERROR_INVALID_ARGUMENT;
        }
    }
    const mv_result r = miyov::ui::create(*app, kind, out_signal);
    if (r != MV_OK) {
        return r;
    }
    mv_signal *s = *out_signal;
    try {
        for (size_t i = 0; i < dep_count; ++i) {
            s->deps.push_back(deps[i]);
            deps[i]->dependents.push_back(s);
        }
    } catch (const std::bad_alloc &) {
        mv_signal_destroy(s);
        *out_signal = nullptr;
        return MV_ERROR_OUT_OF_MEMORY;
    }
    s->compute = compute;
    s->compute_userdata = userdata;
    compute(s, userdata);
    return MV_OK;
}

void mv_signal_destroy(mv_signal *signal) {
    if (signal == nullptr) {
        return;
    }
    App &app = *signal->app;
    miyov::ui::detach(signal);
    auto it = std::find_if(app.signals.begin(), app.signals.end(),
                           [signal](const std::unique_ptr<mv_signal> &p) { return p.get() == signal; });
    if (it != app.signals.end()) {
        app.signals.erase(it);
    }
}

uint32_t mv_signal_get_kind(const mv_signal *signal) { return signal != nullptr ? signal->kind : 0U; }

mv_result mv_signal_set_number(mv_signal *signal, double value) {
    if (signal == nullptr || signal->kind != MV_SIGNAL_NUMBER || !std::isfinite(value)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (signal->number == value) {
        return MV_OK;
    }
    signal->number = value;
    miyov::ui::notify(signal);
    return MV_OK;
}

double mv_signal_get_number(const mv_signal *signal) {
    return signal != nullptr && signal->kind == MV_SIGNAL_NUMBER ? signal->number : 0.0;
}

mv_result mv_signal_set_text(mv_signal *signal, const char *text_utf8) {
    if (signal == nullptr || signal->kind != MV_SIGNAL_TEXT) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    const char *t = text_utf8 != nullptr ? text_utf8 : "";
    if (signal->text == t) {
        return MV_OK;
    }
    try {
        signal->text = t;
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    miyov::ui::notify(signal);
    return MV_OK;
}

size_t mv_signal_get_text(const mv_signal *signal, char *buffer, size_t buffer_size) {
    if (signal == nullptr || signal->kind != MV_SIGNAL_TEXT) {
        return miyov::ui::copy_out(std::string(), buffer, buffer_size);
    }
    return miyov::ui::copy_out(signal->text, buffer, buffer_size);
}

mv_result mv_signal_subscribe(mv_signal *signal, mv_signal_fn callback, void *userdata,
                              uint32_t *out_subscription_id) {
    if (signal == nullptr || callback == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    try {
        const uint32_t id = signal->next_subscription++;
        signal->subscribers.push_back(mv_signal::Subscriber{id, callback, userdata});
        if (out_subscription_id != nullptr) {
            *out_subscription_id = id;
        }
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    return MV_OK;
}

mv_result mv_signal_unsubscribe(mv_signal *signal, uint32_t subscription_id) {
    if (signal == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    auto it = std::find_if(signal->subscribers.begin(), signal->subscribers.end(),
                           [subscription_id](const mv_signal::Subscriber &s) { return s.id == subscription_id; });
    if (it == signal->subscribers.end()) {
        return MV_ERROR_NOT_FOUND;
    }
    signal->subscribers.erase(it);
    return MV_OK;
}

void mv_app_batch_begin(mv_app *app) {
    if (app != nullptr) {
        ++app->batch_depth;
    }
}

void mv_app_batch_end(mv_app *app) {
    if (app == nullptr || app->batch_depth == 0) {
        return;
    }
    if (--app->batch_depth == 0) {
        miyov::ui::flush_batch(*app);
    }
}

} // extern "C"
