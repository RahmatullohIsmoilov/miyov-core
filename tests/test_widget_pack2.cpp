// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Phase 6 widget pack 2 on the headless backend: Toolbar, StatusBar,
// GroupBox, Card, Expander, Accordion, Hyperlink, Spinner, Toast,
// Separator, ComboBox and Calendar, each driven by the keyboard (plus a
// few clicks) and checked the way a screen reader sees it. Uses only
// public headers.

#include "ui_test_helpers.hpp"
#include <miyov/testing.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using namespace mv_ui_test;

namespace {

void test_toolbar() {
    Fixture f;
    mv_widget *before = create(f.root, MV_WIDGET_BUTTON, "Before");
    mv_widget *bar = create(f.root, MV_WIDGET_TOOLBAR);
    mv_widget_set_accessible_label(bar, "Formatting");
    mv_widget *bold = create(bar, MV_WIDGET_BUTTON, "Bold");
    mv_widget *italic = create(bar, MV_WIDGET_BUTTON, "Italic");
    mv_widget *sep = create(bar, MV_WIDGET_SEPARATOR);
    mv_widget *wrap = create(bar, MV_WIDGET_CHECKBOX, "Wrap");
    mv_widget *after = create(f.root, MV_WIDGET_BUTTON, "After");
    f.update();

    mv_a11y_node *n = mv_widget_a11y_node(bar);
    MV_CHECK_EQ(role(n), static_cast<uint32_t>(MV_A11Y_ROLE_TOOLBAR));
    MV_CHECK_EQ(mv_a11y_node_get_orientation(n), static_cast<uint32_t>(MV_A11Y_ORIENTATION_HORIZONTAL));
    MV_CHECK_EQ(role(mv_widget_a11y_node(sep)), static_cast<uint32_t>(MV_A11Y_ROLE_SEPARATOR));
    MV_CHECK((state(mv_widget_a11y_node(sep)) & MV_A11Y_STATE_FOCUSABLE) == 0U);
    // A separator in a toolbar is a vertical line.
    MV_CHECK(frame_of(sep).height > frame_of(sep).width);

    // One Tab stop: Before -> Bold -> After.
    key(f.win, MV_KEY_TAB);
    MV_CHECK(f.focus() == before);
    key(f.win, MV_KEY_TAB);
    MV_CHECK(f.focus() == bold);
    MV_CHECK_STR(label(focused(f.win)), "Bold");
    key(f.win, MV_KEY_RIGHT);
    MV_CHECK(f.focus() == italic);
    key(f.win, MV_KEY_RIGHT); // skips the separator
    MV_CHECK(f.focus() == wrap);
    key(f.win, MV_KEY_RIGHT); // wraps around
    MV_CHECK(f.focus() == bold);
    key(f.win, MV_KEY_LEFT);
    MV_CHECK(f.focus() == wrap);
    key(f.win, MV_KEY_HOME);
    MV_CHECK(f.focus() == bold);
    key(f.win, MV_KEY_END);
    MV_CHECK(f.focus() == wrap);
    key(f.win, MV_KEY_SPACE); // the checkbox still works
    MV_CHECK(mv_widget_get_value(wrap) != 0.0);
    key(f.win, MV_KEY_LEFT);
    MV_CHECK(f.focus() == italic);
    key(f.win, MV_KEY_TAB);
    MV_CHECK(f.focus() == after);
    // Back in: the toolbar remembers the item last focused.
    key(f.win, MV_KEY_TAB, MV_MOD_SHIFT);
    MV_CHECK(f.focus() == italic);
    key(f.win, MV_KEY_TAB, MV_MOD_SHIFT);
    MV_CHECK(f.focus() == before);

    // The focused item going away leaves the toolbar usable.
    mv_widget_destroy(italic);
    f.update();
    key(f.win, MV_KEY_TAB);
    MV_CHECK(f.focus() == bold || f.focus() == wrap);
    // Toggles and checkboxes keep their label on one line in a toolbar (they
    // used to be shrunk to one letter per line), at 1.25x as on a laptop.
    {
        set_env("MIYOV_SCALE", "1.25");
        Fixture g(1100, 760);
        set_env("MIYOV_SCALE", nullptr);
        mv_widget *tb = create(g.root, MV_WIDGET_TOOLBAR);
        for (const char *t : {"Animate", "Accent"}) {
            create(tb, MV_WIDGET_BUTTON, t);
        }
        mv_widget *bigger = create(tb, MV_WIDGET_TOGGLE, "Bigger text");
        create(tb, MV_WIDGET_SEPARATOR);
        for (const char *t : {"Notify", "Print", "Inspector"}) {
            create(tb, MV_WIDGET_BUTTON, t);
        }
        mv_widget *check = create(tb, MV_WIDGET_CHECKBOX, "Word wrap");
        mv_widget *body = create(g.root, MV_WIDGET_ROW);
        mv_widget_set_size(body, 0.0f, 400.0f);
        g.update();
        MV_CHECK(frame_of(tb).height < 60.0f);
        MV_CHECK(frame_of(bigger).width > frame_of(bigger).height * 2.0f);
        MV_CHECK(frame_of(check).width > frame_of(check).height * 2.0f);
    }
}

void test_status_bar() {
    Fixture f;
    create(f.root, MV_WIDGET_TEXT_INPUT);
    mv_widget *status = create(f.root, MV_WIDGET_STATUS_BAR, "Ready");
    mv_widget *pos = create(status, MV_WIDGET_LABEL, "Ln 1, Col 1");
    f.update();
    mv_a11y_node *n = mv_widget_a11y_node(status);
    MV_CHECK_EQ(role(n), static_cast<uint32_t>(MV_A11Y_ROLE_STATUS));
    MV_CHECK_EQ(mv_a11y_node_get_live(n), static_cast<uint32_t>(MV_A11Y_LIVE_POLITE));
    MV_CHECK_STR(value(n), "Ready");
    MV_CHECK((state(n) & MV_A11Y_STATE_FOCUSABLE) == 0U);
    mv_widget_set_text(status, "Saved 3 files");
    f.update();
    MV_CHECK_STR(value(n), "Saved 3 files");
    // The field sits at the right end, the bar spans the window.
    MV_CHECK(frame_of(status).width > 800.0f);
    MV_CHECK(frame_of(pos).x > frame_of(status).x + frame_of(status).width * 0.5f);
    // Not a Tab stop.
    key(f.win, MV_KEY_TAB);
    key(f.win, MV_KEY_TAB);
    MV_CHECK(f.focus() == nullptr || mv_widget_get_kind(f.focus()) == MV_WIDGET_TEXT_INPUT);
}

void test_group_box_and_card() {
    Fixture f;
    mv_widget *group = create(f.root, MV_WIDGET_GROUP_BOX, "Network");
    mv_widget *check = create(group, MV_WIDGET_CHECKBOX, "Use proxy");
    mv_widget *card = create(f.root, MV_WIDGET_CARD, "Storage");
    mv_widget *bar = create(card, MV_WIDGET_PROGRESS_BAR, "Used");
    mv_widget *plain = create(f.root, MV_WIDGET_CARD);
    create(plain, MV_WIDGET_LABEL, "No title");
    f.update();
    MV_CHECK_EQ(role(mv_widget_a11y_node(group)), static_cast<uint32_t>(MV_A11Y_ROLE_GROUP));
    MV_CHECK_STR(label(mv_widget_a11y_node(group)), "Network");
    MV_CHECK_EQ(role(mv_widget_a11y_node(card)), static_cast<uint32_t>(MV_A11Y_ROLE_GROUP));
    MV_CHECK_STR(label(mv_widget_a11y_node(card)), "Storage");
    // Content sits below the caption, inside the frame.
    MV_CHECK(frame_of(check).y > frame_of(group).y + 12.0f);
    MV_CHECK(frame_of(check).x >= frame_of(group).x + 8.0f);
    MV_CHECK(frame_of(bar).y > frame_of(card).y + 20.0f);
    MV_CHECK(mv_a11y_node_parent(mv_widget_a11y_node(check)) == mv_widget_a11y_node(group));
    // The app's own padding holds, also at the top and next to a title.
    mv_layout_style st{};
    st.struct_size = sizeof(st);
    mv_widget *label_in_plain = mv_widget_child_at(plain, 0);
    MV_CHECK_EQ(mv_widget_get_layout_style(plain, &st), MV_OK);
    st.padding = mv_edges{4.0f, 4.0f, 4.0f, 4.0f};
    MV_CHECK_EQ(mv_widget_set_layout_style(plain, &st), MV_OK);
    f.update();
    MV_CHECK_EQ(frame_of(label_in_plain).y, frame_of(plain).y + 4.0f);
    mv_widget_set_text(plain, "Now a title");
    f.update();
    MV_CHECK(frame_of(label_in_plain).y > frame_of(plain).y + 20.0f);
    mv_widget_set_text(plain, "");
    f.update();
    MV_CHECK_EQ(frame_of(label_in_plain).y, frame_of(plain).y + 4.0f);
    key(f.win, MV_KEY_TAB);
    MV_CHECK(f.focus() == check); // groups are not Tab stops themselves
}

void test_expander() {
    Fixture f;
    mv_widget *ex = create(f.root, MV_WIDGET_EXPANDER, "Advanced options");
    mv_widget *inner = create(ex, MV_WIDGET_CHECKBOX, "Verbose logging");
    mv_widget *after = create(f.root, MV_WIDGET_BUTTON, "OK");
    Counter c;
    connect(ex, MV_WIDGET_EVENT_CHANGE, &c);
    f.update();
    mv_a11y_node *n = mv_widget_a11y_node(ex);
    MV_CHECK_EQ(role(n), static_cast<uint32_t>(MV_A11Y_ROLE_BUTTON));
    MV_CHECK_STR(label(n), "Advanced options");
    MV_CHECK((state(n) & MV_A11Y_STATE_EXPANDABLE) != 0U);
    MV_CHECK((state(n) & MV_A11Y_STATE_EXPANDED) == 0U);
    MV_CHECK(mv_widget_get_value(ex) == 0.0);
    const float closed_height = frame_of(ex).height;

    // Collapsed content is not a Tab stop.
    key(f.win, MV_KEY_TAB);
    MV_CHECK(f.focus() == ex);
    key(f.win, MV_KEY_TAB);
    MV_CHECK(f.focus() == after);
    key(f.win, MV_KEY_TAB, MV_MOD_SHIFT);
    MV_CHECK(f.focus() == ex);

    key(f.win, MV_KEY_SPACE);
    MV_CHECK(mv_widget_get_value(ex) == 1.0);
    MV_CHECK_EQ(c.change, 1);
    MV_CHECK((state(n) & MV_A11Y_STATE_EXPANDED) != 0U);
    mv_app_advance_animations(f.app, 1000);
    f.update();
    MV_CHECK(frame_of(ex).height > closed_height + 10.0f);
    MV_CHECK(mv_widget_is_visible(inner));
    key(f.win, MV_KEY_TAB);
    MV_CHECK(f.focus() == inner);
    key(f.win, MV_KEY_TAB, MV_MOD_SHIFT);
    MV_CHECK(f.focus() == ex);

    key(f.win, MV_KEY_LEFT);
    MV_CHECK(mv_widget_get_value(ex) == 0.0);
    key(f.win, MV_KEY_LEFT); // already closed: no change
    MV_CHECK_EQ(c.change, 2);
    mv_app_advance_animations(f.app, 1000);
    f.update();
    MV_CHECK(frame_of(ex).height == closed_height);
    key(f.win, MV_KEY_RIGHT);
    MV_CHECK(mv_widget_get_value(ex) == 1.0);
    a11y_do(f.win, n, MV_A11Y_ACTION_COLLAPSE);
    MV_CHECK(mv_widget_get_value(ex) == 0.0);
    a11y_do(f.win, n, MV_A11Y_ACTION_EXPAND);
    MV_CHECK(mv_widget_get_value(ex) == 1.0);
    mv_app_advance_animations(f.app, 1000);
    f.update();
    // A click on the header toggles; a click on the content does not.
    mv_rect h = frame_of(ex);
    click(f.win, mv_point{h.x + 40.0f, h.y + 10.0f});
    MV_CHECK(mv_widget_get_value(ex) == 0.0);
    // Finished animations leave no timer behind.
    mv_app_advance_animations(f.app, 1000);
    MV_CHECK_EQ(stats_of(f.app).timers, 0U);
    MV_CHECK_EQ(stats_of(f.app).animations, 0U);
}

void test_accordion() {
    Fixture f;
    mv_widget *acc = create(f.root, MV_WIDGET_ACCORDION);
    mv_widget *s[3] = {nullptr, nullptr, nullptr};
    const char *titles[3] = {"General", "Privacy", "About"};
    for (int i = 0; i < 3; ++i) {
        MV_CHECK_EQ(mv_accordion_add_section(acc, titles[i], &s[i]), MV_OK);
        create(s[i], MV_WIDGET_LABEL, "Content");
    }
    mv_widget *after = create(f.root, MV_WIDGET_BUTTON, "Done");
    f.update();
    MV_CHECK_EQ(role(mv_widget_a11y_node(acc)), static_cast<uint32_t>(MV_A11Y_ROLE_GROUP));
    MV_CHECK_EQ(mv_widget_get_kind(s[1]), static_cast<uint32_t>(MV_WIDGET_EXPANDER));
    MV_CHECK_STR(label(mv_widget_a11y_node(s[2])), "About");

    key(f.win, MV_KEY_TAB);
    MV_CHECK(f.focus() == s[0]);
    key(f.win, MV_KEY_DOWN);
    MV_CHECK(f.focus() == s[1]);
    key(f.win, MV_KEY_END);
    MV_CHECK(f.focus() == s[2]);
    key(f.win, MV_KEY_DOWN); // wraps
    MV_CHECK(f.focus() == s[0]);
    key(f.win, MV_KEY_UP);
    MV_CHECK(f.focus() == s[2]);
    key(f.win, MV_KEY_HOME);
    MV_CHECK(f.focus() == s[0]);
    key(f.win, MV_KEY_SPACE);
    MV_CHECK(mv_widget_get_value(s[0]) == 1.0);
    key(f.win, MV_KEY_DOWN);
    key(f.win, MV_KEY_ENTER);
    // One open at a time.
    MV_CHECK(mv_widget_get_value(s[1]) == 1.0);
    MV_CHECK(mv_widget_get_value(s[0]) == 0.0);
    MV_CHECK((state(mv_widget_a11y_node(s[0])) & MV_A11Y_STATE_EXPANDED) == 0U);
    // Each header is one Tab stop with the open content between.
    key(f.win, MV_KEY_TAB);
    MV_CHECK(f.focus() == s[2] || f.focus() == after);

    MV_CHECK_EQ(mv_accordion_set_multiple(acc, true), MV_OK);
    mv_widget_set_value(s[2], 1.0);
    MV_CHECK(mv_widget_get_value(s[1]) == 1.0);
    MV_CHECK(mv_widget_get_value(s[2]) == 1.0);
    MV_CHECK_EQ(mv_accordion_add_section(nullptr, "x", nullptr), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK(mv_accordion_set_multiple(after, true) != MV_OK);
    mv_app_advance_animations(f.app, 1000);
    MV_CHECK_EQ(stats_of(f.app).timers, 0U);
}

void test_hyperlink() {
    const std::string log = temp_dir() + "/miyov_test_open_url.log";
    std::remove(log.c_str());
    set_env("MIYOV_OPEN_URL_LOG", log.c_str());
    {
        Fixture f;
        mv_widget *link = create(f.root, MV_WIDGET_HYPERLINK, "Project website");
        mv_widget *handled = create(f.root, MV_WIDGET_HYPERLINK, "Licenses");
        MV_CHECK_EQ(mv_hyperlink_set_url(link, "https://example.org/miyov"), MV_OK);
        Counter c;
        connect(handled, MV_WIDGET_EVENT_ACTIVATE, &c);
        f.update();
        mv_a11y_node *n = mv_widget_a11y_node(link);
        MV_CHECK_EQ(role(n), static_cast<uint32_t>(MV_A11Y_ROLE_LINK));
        MV_CHECK_STR(label(n), "Project website");
        char url[128] = {0};
        mv_a11y_node_get_url(n, url, sizeof(url));
        MV_CHECK_STR(std::string(url), "https://example.org/miyov");
        char url2[128] = {0};
        MV_CHECK_EQ(mv_hyperlink_get_url(link, url2, sizeof(url2)), std::string("https://example.org/miyov").size());
        MV_CHECK((state(n) & MV_A11Y_STATE_FOCUSABLE) != 0U);
        MV_CHECK(frame_of(link).width > 40.0f);

        key(f.win, MV_KEY_TAB);
        MV_CHECK(f.focus() == link);
        key(f.win, MV_KEY_ENTER); // no handler: opens the URL
        MV_CHECK_STR(read_file(log), "https://example.org/miyov\n");
        key(f.win, MV_KEY_SPACE); // links are not buttons
        MV_CHECK_STR(read_file(log), "https://example.org/miyov\n");
        key(f.win, MV_KEY_TAB);
        MV_CHECK(f.focus() == handled);
        key(f.win, MV_KEY_ENTER);
        MV_CHECK_EQ(c.activate, 1);
        click(f.win, center_of(handled));
        MV_CHECK_EQ(c.activate, 2);
        a11y_do(f.win, mv_widget_a11y_node(handled), MV_A11Y_ACTION_CLICK);
        MV_CHECK_EQ(c.activate, 3);
        // Only http(s), file and mailto URLs are opened.
        MV_CHECK(mv_desktop_open_url("ftp://example.org/") != MV_OK);
        MV_CHECK(mv_desktop_open_url("https://bad\nurl") != MV_OK);
        MV_CHECK(mv_desktop_open_url("javascript:alert(1)") != MV_OK);
        MV_CHECK_EQ(mv_desktop_open_url("mailto:team@example.org"), MV_OK);
        MV_CHECK_STR(read_file(log), "https://example.org/miyov\nmailto:team@example.org\n");
    }
    set_env("MIYOV_OPEN_URL_LOG", nullptr);
    std::remove(log.c_str());
}

void test_spinner() {
    Fixture f;
    mv_widget *spin = create(f.root, MV_WIDGET_SPINNER, "Loading messages");
    f.update();
    mv_a11y_node *n = mv_widget_a11y_node(spin);
    MV_CHECK_EQ(role(n), static_cast<uint32_t>(MV_A11Y_ROLE_PROGRESS_BAR));
    MV_CHECK_STR(label(n), "Loading messages");
    MV_CHECK((state(n) & MV_A11Y_STATE_BUSY) != 0U);
    MV_CHECK((state(n) & MV_A11Y_STATE_FOCUSABLE) == 0U);
    double v = 0.0;
    MV_CHECK(mv_a11y_node_get_numeric_value(n, &v) != MV_OK); // indeterminate
    MV_CHECK(mv_widget_get_value(spin) == 1.0);
    // Spinning while shown: one animation clock.
    mv_app_stats s = stats_of(f.app);
    MV_CHECK_EQ(s.animations, 1U);
    MV_CHECK_EQ(s.timers, 1U);
    const uint64_t frames = s.animation_frames;
    mv_app_advance_animations(f.app, 100);
    f.update();
    MV_CHECK(stats_of(f.app).animation_frames > frames);
    // Hidden: the clock stops.
    mv_widget_set_visible(spin, false);
    f.update();
    mv_app_advance_animations(f.app, 16);
    MV_CHECK_EQ(stats_of(f.app).timers, 0U);
    MV_CHECK_EQ(stats_of(f.app).animations, 0U);
    mv_widget_set_visible(spin, true);
    f.update();
    MV_CHECK_EQ(stats_of(f.app).animations, 1U);
    // Done: not busy, no timers.
    mv_widget_set_value(spin, 0.0);
    f.update();
    MV_CHECK((state(n) & MV_A11Y_STATE_BUSY) == 0U);
    MV_CHECK_EQ(stats_of(f.app).timers, 0U);
    MV_CHECK_EQ(stats_of(f.app).animations, 0U);
    // Animations off: busy, drawn still, no clock.
    mv_app_set_animations(f.app, MV_ANIMATIONS_OFF);
    mv_widget_set_value(spin, 1.0);
    f.update();
    MV_CHECK((state(n) & MV_A11Y_STATE_BUSY) != 0U);
    MV_CHECK_EQ(stats_of(f.app).timers, 0U);
    mv_widget_destroy(spin);
    f.update();
    MV_CHECK_EQ(stats_of(f.app).animations, 0U);
}

void test_toast() {
    Fixture f;
    mv_widget *edit = create(f.root, MV_WIDGET_TEXT_INPUT);
    mv_widget *toast = create(f.root, MV_WIDGET_TOAST);
    Counter c;
    connect(toast, MV_WIDGET_EVENT_ACTIVATE, &c);
    connect(toast, MV_WIDGET_EVENT_CLOSE, &c);
    f.update();
    key(f.win, MV_KEY_TAB);
    MV_CHECK(f.focus() == edit);

    MV_CHECK_EQ(mv_toast_show(toast, "Message archived", 4000, false), MV_OK);
    f.update();
    mv_a11y_node *n = mv_widget_a11y_node(toast);
    MV_CHECK_EQ(role(n), static_cast<uint32_t>(MV_A11Y_ROLE_STATUS));
    MV_CHECK_EQ(mv_a11y_node_get_live(n), static_cast<uint32_t>(MV_A11Y_LIVE_POLITE));
    MV_CHECK_STR(value(n), "Message archived");
    MV_CHECK(f.focus() == edit); // announced, focus stays
    const mv_rect r = frame_of(toast);
    MV_CHECK(r.y > 700.0f);                         // at the bottom
    MV_CHECK(r.x > 100.0f && r.x + r.width < 800.0f); // centered
    // Without an action it is not reachable with F6 and not a Tab stop.
    key(f.win, MV_KEY_F6);
    MV_CHECK(f.focus() == edit);

    // An action: F6 reaches it, Enter runs it, the toast closes and the
    // focus returns.
    MV_CHECK_EQ(mv_toast_set_action(toast, "Undo"), MV_OK);
    f.update();
    key(f.win, MV_KEY_F6);
    MV_CHECK(f.focus() == toast);
    MV_CHECK(focused(f.win) == n);
    key(f.win, MV_KEY_ENTER);
    MV_CHECK_EQ(c.activate, 1);
    MV_CHECK(f.focus() == edit);
    mv_app_advance_animations(f.app, 1000);
    f.update();
    MV_CHECK_EQ(c.close, 1);
    MV_CHECK(value(n).empty());
    MV_CHECK_EQ(stats_of(f.app).animations, 0U);

    // Escape closes it too.
    mv_toast_show(toast, "Connection lost", 0, true);
    f.update();
    n = mv_widget_a11y_node(toast);
    MV_CHECK_EQ(role(n), static_cast<uint32_t>(MV_A11Y_ROLE_ALERT));
    MV_CHECK_EQ(mv_a11y_node_get_live(n), static_cast<uint32_t>(MV_A11Y_LIVE_ASSERTIVE));
    key(f.win, MV_KEY_F6);
    MV_CHECK(f.focus() == toast);
    key(f.win, MV_KEY_ESCAPE);
    MV_CHECK(f.focus() == edit);
    mv_app_advance_animations(f.app, 1000);
    MV_CHECK_EQ(c.close, 2);

    // A timed toast closes itself, and then no timer is left.
    mv_toast_set_action(toast, nullptr);
    mv_toast_show(toast, "Saved", 50, false);
    f.update();
    MV_CHECK(stats_of(f.app).timers >= 1U);
    run_for(f.app, 1400); // toasts stay at least a second
    mv_app_advance_animations(f.app, 1000);
    f.update();
    MV_CHECK_EQ(c.close, 3);
    MV_CHECK_EQ(stats_of(f.app).timers, 0U);
    MV_CHECK_EQ(mv_toast_show(nullptr, "x", 0, false), MV_ERROR_INVALID_ARGUMENT);
    MV_CHECK(mv_toast_show(edit, "x", 0, false) != MV_OK);
}

void test_separator() {
    Fixture f;
    mv_widget *a = create(f.root, MV_WIDGET_LABEL, "Above");
    mv_widget *sep = create(f.root, MV_WIDGET_SEPARATOR);
    mv_widget *row = create(f.root, MV_WIDGET_ROW);
    create(row, MV_WIDGET_LABEL, "Left");
    mv_widget *vsep = create(row, MV_WIDGET_SEPARATOR);
    create(row, MV_WIDGET_LABEL, "Right");
    f.update();
    (void)a;
    MV_CHECK_EQ(role(mv_widget_a11y_node(sep)), static_cast<uint32_t>(MV_A11Y_ROLE_SEPARATOR));
    MV_CHECK(frame_of(sep).width > frame_of(sep).height); // horizontal in a column
    MV_CHECK(frame_of(vsep).height > frame_of(vsep).width); // vertical in a row
    MV_CHECK_EQ(mv_a11y_node_get_orientation(mv_widget_a11y_node(sep)),
                static_cast<uint32_t>(MV_A11Y_ORIENTATION_HORIZONTAL));
    MV_CHECK_EQ(mv_a11y_node_get_orientation(mv_widget_a11y_node(vsep)),
                static_cast<uint32_t>(MV_A11Y_ORIENTATION_VERTICAL));
    key(f.win, MV_KEY_TAB);
    MV_CHECK(f.focus() == nullptr);
}

void test_combo_box() {
    Fixture f;
    mv_widget *combo = create(f.root, MV_WIDGET_COMBO_BOX);
    mv_widget_set_accessible_label(combo, "Country");
    // Its text field shows the hint.
    MV_CHECK_EQ(mv_widget_set_placeholder(combo, "Type a country"), MV_OK);
    char hint[64] = {0};
    mv_a11y_node_get_description(mv_widget_a11y_node(mv_widget_child_at(combo, 0)), hint, sizeof(hint));
    MV_CHECK_STR(std::string(hint), "Type a country");
    const char *items[] = {"Uzbekistan", "Ukraine", "United Kingdom", "United States", "Germany", "Uruguay"};
    for (const char *i : items) {
        mv_widget_add_item(combo, i);
    }
    mv_widget *after = create(f.root, MV_WIDGET_BUTTON, "Next");
    Counter c;
    connect(combo, MV_WIDGET_EVENT_CHANGE, &c);
    connect(combo, MV_WIDGET_EVENT_SUBMIT, &c);
    f.update();
    mv_a11y_node *n = mv_widget_a11y_node(combo);
    MV_CHECK_EQ(role(n), static_cast<uint32_t>(MV_A11Y_ROLE_COMBO_BOX));
    MV_CHECK((state(n) & MV_A11Y_STATE_EXPANDABLE) != 0U);
    MV_CHECK((state(n) & MV_A11Y_STATE_EXPANDED) == 0U);
    MV_CHECK(mv_widget_get_value(combo) == -1.0);

    key(f.win, MV_KEY_TAB);
    mv_a11y_node *edit = focused(f.win);
    MV_CHECK_EQ(role(edit), static_cast<uint32_t>(MV_A11Y_ROLE_TEXT_INPUT));
    MV_CHECK_EQ(mv_a11y_node_get_auto_complete(edit), static_cast<uint32_t>(MV_A11Y_AUTO_COMPLETE_LIST));
    MV_CHECK_STR(label(edit), "Country");
    // Hidden and shown again (with its parent, as a card that animates out
    // and back): the field still reads "Country", not an unnamed edit.
    mv_widget_set_visible(f.root, false);
    f.update();
    mv_widget_set_visible(f.root, true);
    f.update();
    MV_CHECK_STR(label(edit), "Country");
    key(f.win, MV_KEY_TAB, MV_MOD_SHIFT);
    key(f.win, MV_KEY_TAB);
    MV_CHECK(focused(f.win) == edit);

    // Typing filters by prefix and opens the suggestions.
    type_text(f.win, "U");
    MV_CHECK_EQ(mv_combo_box_suggestion_count(combo), 5U);
    MV_CHECK((state(n) & MV_A11Y_STATE_EXPANDED) != 0U);
    type_text(f.win, "n");
    MV_CHECK_EQ(mv_combo_box_suggestion_count(combo), 2U); // United Kingdom, United States
    MV_CHECK_STR(text_of(combo), "Un");
    MV_CHECK(c.change >= 2);
    std::vector<mv_a11y_node *> opts = nodes(combo, MV_A11Y_ROLE_LIST_BOX_OPTION);
    size_t shown = 0;
    for (mv_a11y_node *o : opts) {
        if ((state(o) & MV_A11Y_STATE_HIDDEN) == 0U) {
            ++shown;
        }
    }
    MV_CHECK_EQ(shown, 2U);
    MV_CHECK_EQ(nodes(combo, MV_A11Y_ROLE_LIST_BOX).size(), 1U);

    // Down highlights the first suggestion: the screen reader hears it.
    key(f.win, MV_KEY_DOWN);
    MV_CHECK_STR(label(focused(f.win)), "United Kingdom");
    MV_CHECK((state(focused(f.win)) & MV_A11Y_STATE_SELECTED) != 0U);
    key(f.win, MV_KEY_DOWN);
    MV_CHECK_STR(label(focused(f.win)), "United States");
    key(f.win, MV_KEY_UP);
    MV_CHECK_STR(label(focused(f.win)), "United Kingdom");
    key(f.win, MV_KEY_ENTER);
    MV_CHECK_STR(text_of(combo), "United Kingdom");
    MV_CHECK(mv_widget_get_value(combo) == 2.0);
    MV_CHECK((state(n) & MV_A11Y_STATE_EXPANDED) == 0U);
    MV_CHECK(focused(f.win) == edit);
    MV_CHECK_STR(value(n), "United Kingdom");

    // Enter with the popup closed submits the text.
    key(f.win, MV_KEY_ENTER);
    MV_CHECK_EQ(c.submit, 1);

    // Alt+Down shows every item; Escape closes without changing the text.
    key(f.win, MV_KEY_DOWN, MV_MOD_ALT);
    MV_CHECK((state(n) & MV_A11Y_STATE_EXPANDED) != 0U);
    MV_CHECK_EQ(mv_combo_box_suggestion_count(combo), 6U);
    key(f.win, MV_KEY_ESCAPE);
    MV_CHECK((state(n) & MV_A11Y_STATE_EXPANDED) == 0U);
    MV_CHECK_STR(text_of(combo), "United Kingdom");
    MV_CHECK(f.focus() != nullptr);

    // Free text: value -1.
    mv_widget_set_text(combo, "Atlantis");
    f.update();
    MV_CHECK(mv_widget_get_value(combo) == -1.0);
    mv_widget_set_text(combo, "germany");
    MV_CHECK(mv_widget_get_value(combo) == -1.0); // the value needs the exact item
    mv_widget_set_text(combo, "Germany");
    MV_CHECK(mv_widget_get_value(combo) == 4.0);
    mv_widget_set_value(combo, 0.0);
    MV_CHECK_STR(text_of(combo), "Uzbekistan");

    // Contains completion.
    MV_CHECK_EQ(mv_combo_box_set_completion(combo, MV_COMBO_CONTAINS), MV_OK);
    mv_widget_set_text(combo, "");
    f.update();
    type_text(f.win, "stan");
    MV_CHECK_EQ(mv_combo_box_suggestion_count(combo), 1U);
    a11y_do(f.win, opts.empty() ? n : nodes(combo, MV_A11Y_ROLE_LIST_BOX_OPTION)[0], MV_A11Y_ACTION_CLICK);
    MV_CHECK_STR(text_of(combo), "Uzbekistan");
    key(f.win, MV_KEY_TAB);
    MV_CHECK(f.focus() == after);
    MV_CHECK_EQ(mv_combo_box_set_completion(after, MV_COMBO_NONE), MV_ERROR_INVALID_ARGUMENT);
}

void test_calendar() {
    Fixture f;
    mv_app_set_locale(f.app, "en-US");
    mv_widget *cal = create(f.root, MV_WIDGET_CALENDAR);
    Counter c;
    connect(cal, MV_WIDGET_EVENT_CHANGE, &c);
    connect(cal, MV_WIDGET_EVENT_ACTIVATE, &c);
    MV_CHECK_EQ(mv_date_picker_set_date(cal, 2026, 3, 18), MV_OK); // a Wednesday
    f.update();
    c.change = 0;
    mv_a11y_node *n = mv_widget_a11y_node(cal);
    MV_CHECK_EQ(role(n), static_cast<uint32_t>(MV_A11Y_ROLE_GROUP));
    MV_CHECK_STR(label(n), "March 2026");
    std::vector<mv_a11y_node *> grid = nodes(cal, MV_A11Y_ROLE_GRID);
    MV_CHECK_EQ(grid.size(), 1U);
    MV_CHECK_EQ(nodes(cal, MV_A11Y_ROLE_GRID_CELL).size(), 42U);
    MV_CHECK_EQ(nodes(cal, MV_A11Y_ROLE_BUTTON).size(), 2U); // previous / next month

    key(f.win, MV_KEY_TAB);
    MV_CHECK(f.focus() == cal);
    mv_a11y_node *cell = focused(f.win);
    MV_CHECK_EQ(role(cell), static_cast<uint32_t>(MV_A11Y_ROLE_GRID_CELL));
    MV_CHECK_STR(label(cell), "Wednesday, March 18, 2026");
    MV_CHECK((state(cell) & MV_A11Y_STATE_SELECTED) != 0U);
    uint32_t row = 0;
    uint32_t col = 0;
    mv_a11y_node_get_table_index(cell, &row, &col);
    MV_CHECK_EQ(col, 3U); // Sunday first in en-US

    key(f.win, MV_KEY_RIGHT);
    MV_CHECK_STR(label(focused(f.win)), "Thursday, March 19, 2026");
    key(f.win, MV_KEY_DOWN);
    MV_CHECK_STR(label(focused(f.win)), "Thursday, March 26, 2026");
    key(f.win, MV_KEY_HOME);
    MV_CHECK_STR(label(focused(f.win)), "Sunday, March 22, 2026");
    key(f.win, MV_KEY_END);
    MV_CHECK_STR(label(focused(f.win)), "Saturday, March 28, 2026");
    key(f.win, MV_KEY_PAGE_DOWN);
    MV_CHECK_STR(label(focused(f.win)), "Tuesday, April 28, 2026");
    MV_CHECK_STR(label(n), "April 2026");
    key(f.win, MV_KEY_PAGE_UP, MV_MOD_SHIFT);
    MV_CHECK_STR(label(focused(f.win)), "Monday, April 28, 2025");
    key(f.win, MV_KEY_PAGE_DOWN, MV_MOD_SHIFT);
    MV_CHECK_EQ(c.change, 0); // moving is not choosing
    key(f.win, MV_KEY_SPACE);
    MV_CHECK_EQ(c.change, 1);
    int32_t y = 0;
    uint32_t m = 0;
    uint32_t d = 0;
    mv_date_picker_get_date(cal, &y, &m, &d);
    MV_CHECK(y == 2026 && m == 4 && d == 28);
    key(f.win, MV_KEY_LEFT);
    key(f.win, MV_KEY_ENTER);
    MV_CHECK_EQ(c.activate, 1);
    mv_date_picker_get_date(cal, &y, &m, &d);
    MV_CHECK(y == 2026 && m == 4 && d == 27);
    // January 31 + one month: the last day of February.
    mv_date_picker_set_date(cal, 2026, 1, 31);
    f.update();
    key(f.win, MV_KEY_PAGE_DOWN);
    MV_CHECK_STR(label(focused(f.win)), "Saturday, February 28, 2026");

    // A range: dates outside are disabled and cannot be chosen.
    const double lo = mv_widget_get_value(cal) - 2.0;
    MV_CHECK_EQ(mv_widget_set_range(cal, lo, lo + 10.0, 0.0), MV_OK);
    f.update();
    for (int i = 0; i < 15; ++i) {
        key(f.win, MV_KEY_LEFT);
    }
    key(f.win, MV_KEY_ENTER);
    MV_CHECK_EQ(mv_widget_get_value(cal), lo);

    // Locale: German labels, Monday first.
    MV_CHECK_EQ(mv_widget_set_range(cal, -1e9, 1e9, 0.0), MV_OK);
    mv_date_picker_set_date(cal, 2026, 3, 18);
    mv_app_set_locale(f.app, "de");
    f.update();
    MV_CHECK_STR(label(n), "März 2026");
    cell = focused(f.win);
    MV_CHECK_STR(label(cell), "Mittwoch, 18. März 2026");
    mv_a11y_node_get_table_index(cell, &row, &col);
    MV_CHECK_EQ(col, 2U);
    // A screen reader click chooses a day.
    std::vector<mv_a11y_node *> cells = nodes(cal, MV_A11Y_ROLE_GRID_CELL);
    a11y_do(f.win, cells[20], MV_A11Y_ACTION_CLICK);
    MV_CHECK((state(cells[20]) & MV_A11Y_STATE_SELECTED) != 0U);
}

void test_kinds_and_errors() {
    Fixture f;
    for (uint32_t k = MV_WIDGET_TOOLBAR; k <= MV_WIDGET_CALENDAR; ++k) {
        mv_widget *w = nullptr;
        MV_CHECK_EQ(mv_widget_create(f.root, k, &w), MV_OK);
        MV_CHECK(w != nullptr && mv_widget_get_kind(w) == k);
        MV_CHECK(mv_widget_a11y_node(w) != nullptr);
    }
    mv_widget *w = nullptr;
    MV_CHECK(mv_widget_create(f.root, MV_WIDGET_CALENDAR + 1U, &w) != MV_OK);
    f.update();
    // Painting every kind leaves only the spinner's clock running.
    MV_CHECK_EQ(stats_of(f.app).animations, 1U);
}

} // namespace

int main() {
    test_toolbar();
    test_status_bar();
    test_group_box_and_card();
    test_expander();
    test_accordion();
    test_hyperlink();
    test_spinner();
    test_toast();
    test_separator();
    test_combo_box();
    test_calendar();
    test_kinds_and_errors();
    MV_TEST_MAIN_END();
}
