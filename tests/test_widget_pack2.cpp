// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// Phase 6 widget pack 2 on the headless backend: Toolbar, StatusBar,
// GroupBox, Card, Expander, Accordion, Hyperlink, Spinner, Toast,
// Separator, ComboBox and Calendar, each driven by the keyboard (plus a
// few clicks) and checked the way a screen reader sees it. Uses only
// public headers.

#include "ui_test_helpers.hpp"

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using namespace vx_ui_test;

namespace {

void test_toolbar() {
    Fixture f;
    vx_widget *before = create(f.root, VX_WIDGET_BUTTON, "Before");
    vx_widget *bar = create(f.root, VX_WIDGET_TOOLBAR);
    vx_widget_set_accessible_label(bar, "Formatting");
    vx_widget *bold = create(bar, VX_WIDGET_BUTTON, "Bold");
    vx_widget *italic = create(bar, VX_WIDGET_BUTTON, "Italic");
    vx_widget *sep = create(bar, VX_WIDGET_SEPARATOR);
    vx_widget *wrap = create(bar, VX_WIDGET_CHECKBOX, "Wrap");
    vx_widget *after = create(f.root, VX_WIDGET_BUTTON, "After");
    f.update();

    vx_a11y_node *n = vx_widget_a11y_node(bar);
    VX_CHECK_EQ(role(n), static_cast<uint32_t>(VX_A11Y_ROLE_TOOLBAR));
    VX_CHECK_EQ(vx_a11y_node_get_orientation(n), static_cast<uint32_t>(VX_A11Y_ORIENTATION_HORIZONTAL));
    VX_CHECK_EQ(role(vx_widget_a11y_node(sep)), static_cast<uint32_t>(VX_A11Y_ROLE_SEPARATOR));
    VX_CHECK((state(vx_widget_a11y_node(sep)) & VX_A11Y_STATE_FOCUSABLE) == 0U);
    // A separator in a toolbar is a vertical line.
    VX_CHECK(frame_of(sep).height > frame_of(sep).width);

    // One Tab stop: Before -> Bold -> After.
    key(f.win, VX_KEY_TAB);
    VX_CHECK(f.focus() == before);
    key(f.win, VX_KEY_TAB);
    VX_CHECK(f.focus() == bold);
    VX_CHECK_STR(label(focused(f.win)), "Bold");
    key(f.win, VX_KEY_RIGHT);
    VX_CHECK(f.focus() == italic);
    key(f.win, VX_KEY_RIGHT); // skips the separator
    VX_CHECK(f.focus() == wrap);
    key(f.win, VX_KEY_RIGHT); // wraps around
    VX_CHECK(f.focus() == bold);
    key(f.win, VX_KEY_LEFT);
    VX_CHECK(f.focus() == wrap);
    key(f.win, VX_KEY_HOME);
    VX_CHECK(f.focus() == bold);
    key(f.win, VX_KEY_END);
    VX_CHECK(f.focus() == wrap);
    key(f.win, VX_KEY_SPACE); // the checkbox still works
    VX_CHECK(vx_widget_get_value(wrap) != 0.0);
    key(f.win, VX_KEY_LEFT);
    VX_CHECK(f.focus() == italic);
    key(f.win, VX_KEY_TAB);
    VX_CHECK(f.focus() == after);
    // Back in: the toolbar remembers the item last focused.
    key(f.win, VX_KEY_TAB, VX_MOD_SHIFT);
    VX_CHECK(f.focus() == italic);
    key(f.win, VX_KEY_TAB, VX_MOD_SHIFT);
    VX_CHECK(f.focus() == before);

    // The focused item going away leaves the toolbar usable.
    vx_widget_destroy(italic);
    f.update();
    key(f.win, VX_KEY_TAB);
    VX_CHECK(f.focus() == bold || f.focus() == wrap);
    // Toggles and checkboxes keep their label on one line in a toolbar (they
    // used to be shrunk to one letter per line), at 1.25x as on a laptop.
    {
        set_env("VEXEL_SCALE", "1.25");
        Fixture g(1100, 760);
        set_env("VEXEL_SCALE", nullptr);
        vx_widget *tb = create(g.root, VX_WIDGET_TOOLBAR);
        for (const char *t : {"Animate", "Accent"}) {
            create(tb, VX_WIDGET_BUTTON, t);
        }
        vx_widget *bigger = create(tb, VX_WIDGET_TOGGLE, "Bigger text");
        create(tb, VX_WIDGET_SEPARATOR);
        for (const char *t : {"Notify", "Print", "Inspector"}) {
            create(tb, VX_WIDGET_BUTTON, t);
        }
        vx_widget *check = create(tb, VX_WIDGET_CHECKBOX, "Word wrap");
        vx_widget *body = create(g.root, VX_WIDGET_ROW);
        vx_widget_set_size(body, 0.0f, 400.0f);
        g.update();
        VX_CHECK(frame_of(tb).height < 60.0f);
        VX_CHECK(frame_of(bigger).width > frame_of(bigger).height * 2.0f);
        VX_CHECK(frame_of(check).width > frame_of(check).height * 2.0f);
    }
}

void test_status_bar() {
    Fixture f;
    create(f.root, VX_WIDGET_TEXT_INPUT);
    vx_widget *status = create(f.root, VX_WIDGET_STATUS_BAR, "Ready");
    vx_widget *pos = create(status, VX_WIDGET_LABEL, "Ln 1, Col 1");
    f.update();
    vx_a11y_node *n = vx_widget_a11y_node(status);
    VX_CHECK_EQ(role(n), static_cast<uint32_t>(VX_A11Y_ROLE_STATUS));
    VX_CHECK_EQ(vx_a11y_node_get_live(n), static_cast<uint32_t>(VX_A11Y_LIVE_POLITE));
    VX_CHECK_STR(value(n), "Ready");
    VX_CHECK((state(n) & VX_A11Y_STATE_FOCUSABLE) == 0U);
    vx_widget_set_text(status, "Saved 3 files");
    f.update();
    VX_CHECK_STR(value(n), "Saved 3 files");
    // The field sits at the right end, the bar spans the window.
    VX_CHECK(frame_of(status).width > 800.0f);
    VX_CHECK(frame_of(pos).x > frame_of(status).x + frame_of(status).width * 0.5f);
    // Not a Tab stop.
    key(f.win, VX_KEY_TAB);
    key(f.win, VX_KEY_TAB);
    VX_CHECK(f.focus() == nullptr || vx_widget_get_kind(f.focus()) == VX_WIDGET_TEXT_INPUT);
}

void test_group_box_and_card() {
    Fixture f;
    vx_widget *group = create(f.root, VX_WIDGET_GROUP_BOX, "Network");
    vx_widget *check = create(group, VX_WIDGET_CHECKBOX, "Use proxy");
    vx_widget *card = create(f.root, VX_WIDGET_CARD, "Storage");
    vx_widget *bar = create(card, VX_WIDGET_PROGRESS_BAR, "Used");
    vx_widget *plain = create(f.root, VX_WIDGET_CARD);
    create(plain, VX_WIDGET_LABEL, "No title");
    f.update();
    VX_CHECK_EQ(role(vx_widget_a11y_node(group)), static_cast<uint32_t>(VX_A11Y_ROLE_GROUP));
    VX_CHECK_STR(label(vx_widget_a11y_node(group)), "Network");
    VX_CHECK_EQ(role(vx_widget_a11y_node(card)), static_cast<uint32_t>(VX_A11Y_ROLE_GROUP));
    VX_CHECK_STR(label(vx_widget_a11y_node(card)), "Storage");
    // Content sits below the caption, inside the frame.
    VX_CHECK(frame_of(check).y > frame_of(group).y + 12.0f);
    VX_CHECK(frame_of(check).x >= frame_of(group).x + 8.0f);
    VX_CHECK(frame_of(bar).y > frame_of(card).y + 20.0f);
    VX_CHECK(vx_a11y_node_parent(vx_widget_a11y_node(check)) == vx_widget_a11y_node(group));
    key(f.win, VX_KEY_TAB);
    VX_CHECK(f.focus() == check); // groups are not Tab stops themselves
}

void test_expander() {
    Fixture f;
    vx_widget *ex = create(f.root, VX_WIDGET_EXPANDER, "Advanced options");
    vx_widget *inner = create(ex, VX_WIDGET_CHECKBOX, "Verbose logging");
    vx_widget *after = create(f.root, VX_WIDGET_BUTTON, "OK");
    Counter c;
    connect(ex, VX_WIDGET_ON_CHANGE, &c);
    f.update();
    vx_a11y_node *n = vx_widget_a11y_node(ex);
    VX_CHECK_EQ(role(n), static_cast<uint32_t>(VX_A11Y_ROLE_BUTTON));
    VX_CHECK_STR(label(n), "Advanced options");
    VX_CHECK((state(n) & VX_A11Y_STATE_EXPANDABLE) != 0U);
    VX_CHECK((state(n) & VX_A11Y_STATE_EXPANDED) == 0U);
    VX_CHECK(vx_widget_get_value(ex) == 0.0);
    const float closed_height = frame_of(ex).height;

    // Collapsed content is not a Tab stop.
    key(f.win, VX_KEY_TAB);
    VX_CHECK(f.focus() == ex);
    key(f.win, VX_KEY_TAB);
    VX_CHECK(f.focus() == after);
    key(f.win, VX_KEY_TAB, VX_MOD_SHIFT);
    VX_CHECK(f.focus() == ex);

    key(f.win, VX_KEY_SPACE);
    VX_CHECK(vx_widget_get_value(ex) == 1.0);
    VX_CHECK_EQ(c.change, 1);
    VX_CHECK((state(n) & VX_A11Y_STATE_EXPANDED) != 0U);
    vx_app_advance_animations(f.app, 1000);
    f.update();
    VX_CHECK(frame_of(ex).height > closed_height + 10.0f);
    VX_CHECK(vx_widget_is_visible(inner));
    key(f.win, VX_KEY_TAB);
    VX_CHECK(f.focus() == inner);
    key(f.win, VX_KEY_TAB, VX_MOD_SHIFT);
    VX_CHECK(f.focus() == ex);

    key(f.win, VX_KEY_LEFT);
    VX_CHECK(vx_widget_get_value(ex) == 0.0);
    key(f.win, VX_KEY_LEFT); // already closed: no change
    VX_CHECK_EQ(c.change, 2);
    vx_app_advance_animations(f.app, 1000);
    f.update();
    VX_CHECK(frame_of(ex).height == closed_height);
    key(f.win, VX_KEY_RIGHT);
    VX_CHECK(vx_widget_get_value(ex) == 1.0);
    a11y_do(f.win, n, VX_A11Y_ACTION_COLLAPSE);
    VX_CHECK(vx_widget_get_value(ex) == 0.0);
    a11y_do(f.win, n, VX_A11Y_ACTION_EXPAND);
    VX_CHECK(vx_widget_get_value(ex) == 1.0);
    vx_app_advance_animations(f.app, 1000);
    f.update();
    // A click on the header toggles; a click on the content does not.
    vx_rect h = frame_of(ex);
    click(f.win, vx_point{h.x + 40.0f, h.y + 10.0f});
    VX_CHECK(vx_widget_get_value(ex) == 0.0);
    // Finished animations leave no timer behind.
    vx_app_advance_animations(f.app, 1000);
    VX_CHECK_EQ(stats_of(f.app).timers, 0U);
    VX_CHECK_EQ(stats_of(f.app).animations, 0U);
}

void test_accordion() {
    Fixture f;
    vx_widget *acc = create(f.root, VX_WIDGET_ACCORDION);
    vx_widget *s[3] = {nullptr, nullptr, nullptr};
    const char *titles[3] = {"General", "Privacy", "About"};
    for (int i = 0; i < 3; ++i) {
        VX_CHECK_EQ(vx_accordion_add_section(acc, titles[i], &s[i]), VX_OK);
        create(s[i], VX_WIDGET_LABEL, "Content");
    }
    vx_widget *after = create(f.root, VX_WIDGET_BUTTON, "Done");
    f.update();
    VX_CHECK_EQ(role(vx_widget_a11y_node(acc)), static_cast<uint32_t>(VX_A11Y_ROLE_GROUP));
    VX_CHECK_EQ(vx_widget_get_kind(s[1]), static_cast<uint32_t>(VX_WIDGET_EXPANDER));
    VX_CHECK_STR(label(vx_widget_a11y_node(s[2])), "About");

    key(f.win, VX_KEY_TAB);
    VX_CHECK(f.focus() == s[0]);
    key(f.win, VX_KEY_DOWN);
    VX_CHECK(f.focus() == s[1]);
    key(f.win, VX_KEY_END);
    VX_CHECK(f.focus() == s[2]);
    key(f.win, VX_KEY_DOWN); // wraps
    VX_CHECK(f.focus() == s[0]);
    key(f.win, VX_KEY_UP);
    VX_CHECK(f.focus() == s[2]);
    key(f.win, VX_KEY_HOME);
    VX_CHECK(f.focus() == s[0]);
    key(f.win, VX_KEY_SPACE);
    VX_CHECK(vx_widget_get_value(s[0]) == 1.0);
    key(f.win, VX_KEY_DOWN);
    key(f.win, VX_KEY_ENTER);
    // One open at a time.
    VX_CHECK(vx_widget_get_value(s[1]) == 1.0);
    VX_CHECK(vx_widget_get_value(s[0]) == 0.0);
    VX_CHECK((state(vx_widget_a11y_node(s[0])) & VX_A11Y_STATE_EXPANDED) == 0U);
    // Each header is one Tab stop with the open content between.
    key(f.win, VX_KEY_TAB);
    VX_CHECK(f.focus() == s[2] || f.focus() == after);

    VX_CHECK_EQ(vx_accordion_set_multiple(acc, true), VX_OK);
    vx_widget_set_value(s[2], 1.0);
    VX_CHECK(vx_widget_get_value(s[1]) == 1.0);
    VX_CHECK(vx_widget_get_value(s[2]) == 1.0);
    VX_CHECK_EQ(vx_accordion_add_section(nullptr, "x", nullptr), VX_ERROR_INVALID_ARGUMENT);
    VX_CHECK(vx_accordion_set_multiple(after, true) != VX_OK);
    vx_app_advance_animations(f.app, 1000);
    VX_CHECK_EQ(stats_of(f.app).timers, 0U);
}

void test_hyperlink() {
    const std::string log = temp_dir() + "/vexel_test_open_url.log";
    std::remove(log.c_str());
    set_env("VEXEL_OPEN_URL_LOG", log.c_str());
    {
        Fixture f;
        vx_widget *link = create(f.root, VX_WIDGET_HYPERLINK, "Project website");
        vx_widget *handled = create(f.root, VX_WIDGET_HYPERLINK, "Licenses");
        VX_CHECK_EQ(vx_hyperlink_set_url(link, "https://example.org/vexel"), VX_OK);
        Counter c;
        connect(handled, VX_WIDGET_ON_ACTIVATE, &c);
        f.update();
        vx_a11y_node *n = vx_widget_a11y_node(link);
        VX_CHECK_EQ(role(n), static_cast<uint32_t>(VX_A11Y_ROLE_LINK));
        VX_CHECK_STR(label(n), "Project website");
        char url[128] = {0};
        vx_a11y_node_get_url(n, url, sizeof(url));
        VX_CHECK_STR(std::string(url), "https://example.org/vexel");
        char url2[128] = {0};
        VX_CHECK_EQ(vx_hyperlink_get_url(link, url2, sizeof(url2)), std::string("https://example.org/vexel").size());
        VX_CHECK((state(n) & VX_A11Y_STATE_FOCUSABLE) != 0U);
        VX_CHECK(frame_of(link).width > 40.0f);

        key(f.win, VX_KEY_TAB);
        VX_CHECK(f.focus() == link);
        key(f.win, VX_KEY_ENTER); // no handler: opens the URL
        VX_CHECK_STR(read_file(log), "https://example.org/vexel\n");
        key(f.win, VX_KEY_SPACE); // links are not buttons
        VX_CHECK_STR(read_file(log), "https://example.org/vexel\n");
        key(f.win, VX_KEY_TAB);
        VX_CHECK(f.focus() == handled);
        key(f.win, VX_KEY_ENTER);
        VX_CHECK_EQ(c.activate, 1);
        click(f.win, center_of(handled));
        VX_CHECK_EQ(c.activate, 2);
        a11y_do(f.win, vx_widget_a11y_node(handled), VX_A11Y_ACTION_CLICK);
        VX_CHECK_EQ(c.activate, 3);
        // Only http(s), file and mailto URLs are opened.
        VX_CHECK(vx_desktop_open_url("ftp://example.org/") != VX_OK);
        VX_CHECK(vx_desktop_open_url("https://bad\nurl") != VX_OK);
        VX_CHECK(vx_desktop_open_url("javascript:alert(1)") != VX_OK);
        VX_CHECK_EQ(vx_desktop_open_url("mailto:team@example.org"), VX_OK);
        VX_CHECK_STR(read_file(log), "https://example.org/vexel\nmailto:team@example.org\n");
    }
    set_env("VEXEL_OPEN_URL_LOG", nullptr);
    std::remove(log.c_str());
}

void test_spinner() {
    Fixture f;
    vx_widget *spin = create(f.root, VX_WIDGET_SPINNER, "Loading messages");
    f.update();
    vx_a11y_node *n = vx_widget_a11y_node(spin);
    VX_CHECK_EQ(role(n), static_cast<uint32_t>(VX_A11Y_ROLE_PROGRESS_BAR));
    VX_CHECK_STR(label(n), "Loading messages");
    VX_CHECK((state(n) & VX_A11Y_STATE_BUSY) != 0U);
    VX_CHECK((state(n) & VX_A11Y_STATE_FOCUSABLE) == 0U);
    double v = 0.0;
    VX_CHECK(vx_a11y_node_get_numeric_value(n, &v) != VX_OK); // indeterminate
    VX_CHECK(vx_widget_get_value(spin) == 1.0);
    // Spinning while shown: one animation clock.
    vx_app_stats s = stats_of(f.app);
    VX_CHECK_EQ(s.animations, 1U);
    VX_CHECK_EQ(s.timers, 1U);
    const uint64_t frames = s.animation_frames;
    vx_app_advance_animations(f.app, 100);
    f.update();
    VX_CHECK(stats_of(f.app).animation_frames > frames);
    // Hidden: the clock stops.
    vx_widget_set_visible(spin, false);
    f.update();
    vx_app_advance_animations(f.app, 16);
    VX_CHECK_EQ(stats_of(f.app).timers, 0U);
    VX_CHECK_EQ(stats_of(f.app).animations, 0U);
    vx_widget_set_visible(spin, true);
    f.update();
    VX_CHECK_EQ(stats_of(f.app).animations, 1U);
    // Done: not busy, no timers.
    vx_widget_set_value(spin, 0.0);
    f.update();
    VX_CHECK((state(n) & VX_A11Y_STATE_BUSY) == 0U);
    VX_CHECK_EQ(stats_of(f.app).timers, 0U);
    VX_CHECK_EQ(stats_of(f.app).animations, 0U);
    // Animations off: busy, drawn still, no clock.
    vx_app_set_animations(f.app, VX_ANIMATIONS_OFF);
    vx_widget_set_value(spin, 1.0);
    f.update();
    VX_CHECK((state(n) & VX_A11Y_STATE_BUSY) != 0U);
    VX_CHECK_EQ(stats_of(f.app).timers, 0U);
    vx_widget_destroy(spin);
    f.update();
    VX_CHECK_EQ(stats_of(f.app).animations, 0U);
}

void test_toast() {
    Fixture f;
    vx_widget *edit = create(f.root, VX_WIDGET_TEXT_INPUT);
    vx_widget *toast = create(f.root, VX_WIDGET_TOAST);
    Counter c;
    connect(toast, VX_WIDGET_ON_ACTIVATE, &c);
    connect(toast, VX_WIDGET_ON_CLOSE, &c);
    f.update();
    key(f.win, VX_KEY_TAB);
    VX_CHECK(f.focus() == edit);

    VX_CHECK_EQ(vx_toast_show(toast, "Message archived", 4000, false), VX_OK);
    f.update();
    vx_a11y_node *n = vx_widget_a11y_node(toast);
    VX_CHECK_EQ(role(n), static_cast<uint32_t>(VX_A11Y_ROLE_STATUS));
    VX_CHECK_EQ(vx_a11y_node_get_live(n), static_cast<uint32_t>(VX_A11Y_LIVE_POLITE));
    VX_CHECK_STR(value(n), "Message archived");
    VX_CHECK(f.focus() == edit); // announced, focus stays
    const vx_rect r = frame_of(toast);
    VX_CHECK(r.y > 700.0f);                         // at the bottom
    VX_CHECK(r.x > 100.0f && r.x + r.width < 800.0f); // centered
    // Without an action it is not reachable with F6 and not a Tab stop.
    key(f.win, VX_KEY_F6);
    VX_CHECK(f.focus() == edit);

    // An action: F6 reaches it, Enter runs it, the toast closes and the
    // focus returns.
    VX_CHECK_EQ(vx_toast_set_action(toast, "Undo"), VX_OK);
    f.update();
    key(f.win, VX_KEY_F6);
    VX_CHECK(f.focus() == toast);
    VX_CHECK(focused(f.win) == n);
    key(f.win, VX_KEY_ENTER);
    VX_CHECK_EQ(c.activate, 1);
    VX_CHECK(f.focus() == edit);
    vx_app_advance_animations(f.app, 1000);
    f.update();
    VX_CHECK_EQ(c.close, 1);
    VX_CHECK(value(n).empty());
    VX_CHECK_EQ(stats_of(f.app).animations, 0U);

    // Escape closes it too.
    vx_toast_show(toast, "Connection lost", 0, true);
    f.update();
    n = vx_widget_a11y_node(toast);
    VX_CHECK_EQ(role(n), static_cast<uint32_t>(VX_A11Y_ROLE_ALERT));
    VX_CHECK_EQ(vx_a11y_node_get_live(n), static_cast<uint32_t>(VX_A11Y_LIVE_ASSERTIVE));
    key(f.win, VX_KEY_F6);
    VX_CHECK(f.focus() == toast);
    key(f.win, VX_KEY_ESCAPE);
    VX_CHECK(f.focus() == edit);
    vx_app_advance_animations(f.app, 1000);
    VX_CHECK_EQ(c.close, 2);

    // A timed toast closes itself, and then no timer is left.
    vx_toast_set_action(toast, nullptr);
    vx_toast_show(toast, "Saved", 50, false);
    f.update();
    VX_CHECK(stats_of(f.app).timers >= 1U);
    run_for(f.app, 1400); // toasts stay at least a second
    vx_app_advance_animations(f.app, 1000);
    f.update();
    VX_CHECK_EQ(c.close, 3);
    VX_CHECK_EQ(stats_of(f.app).timers, 0U);
    VX_CHECK_EQ(vx_toast_show(nullptr, "x", 0, false), VX_ERROR_INVALID_ARGUMENT);
    VX_CHECK(vx_toast_show(edit, "x", 0, false) != VX_OK);
}

void test_separator() {
    Fixture f;
    vx_widget *a = create(f.root, VX_WIDGET_LABEL, "Above");
    vx_widget *sep = create(f.root, VX_WIDGET_SEPARATOR);
    vx_widget *row = create(f.root, VX_WIDGET_ROW);
    create(row, VX_WIDGET_LABEL, "Left");
    vx_widget *vsep = create(row, VX_WIDGET_SEPARATOR);
    create(row, VX_WIDGET_LABEL, "Right");
    f.update();
    (void)a;
    VX_CHECK_EQ(role(vx_widget_a11y_node(sep)), static_cast<uint32_t>(VX_A11Y_ROLE_SEPARATOR));
    VX_CHECK(frame_of(sep).width > frame_of(sep).height); // horizontal in a column
    VX_CHECK(frame_of(vsep).height > frame_of(vsep).width); // vertical in a row
    VX_CHECK_EQ(vx_a11y_node_get_orientation(vx_widget_a11y_node(sep)),
                static_cast<uint32_t>(VX_A11Y_ORIENTATION_HORIZONTAL));
    VX_CHECK_EQ(vx_a11y_node_get_orientation(vx_widget_a11y_node(vsep)),
                static_cast<uint32_t>(VX_A11Y_ORIENTATION_VERTICAL));
    key(f.win, VX_KEY_TAB);
    VX_CHECK(f.focus() == nullptr);
}

void test_combo_box() {
    Fixture f;
    vx_widget *combo = create(f.root, VX_WIDGET_COMBO_BOX);
    vx_widget_set_accessible_label(combo, "Country");
    const char *items[] = {"Uzbekistan", "Ukraine", "United Kingdom", "United States", "Germany", "Uruguay"};
    for (const char *i : items) {
        vx_widget_add_item(combo, i);
    }
    vx_widget *after = create(f.root, VX_WIDGET_BUTTON, "Next");
    Counter c;
    connect(combo, VX_WIDGET_ON_CHANGE, &c);
    connect(combo, VX_WIDGET_ON_SUBMIT, &c);
    f.update();
    vx_a11y_node *n = vx_widget_a11y_node(combo);
    VX_CHECK_EQ(role(n), static_cast<uint32_t>(VX_A11Y_ROLE_COMBO_BOX));
    VX_CHECK((state(n) & VX_A11Y_STATE_EXPANDABLE) != 0U);
    VX_CHECK((state(n) & VX_A11Y_STATE_EXPANDED) == 0U);
    VX_CHECK(vx_widget_get_value(combo) == -1.0);

    key(f.win, VX_KEY_TAB);
    vx_a11y_node *edit = focused(f.win);
    VX_CHECK_EQ(role(edit), static_cast<uint32_t>(VX_A11Y_ROLE_TEXT_INPUT));
    VX_CHECK_EQ(vx_a11y_node_get_auto_complete(edit), static_cast<uint32_t>(VX_A11Y_AUTO_COMPLETE_LIST));
    VX_CHECK_STR(label(edit), "Country");
    // Hidden and shown again (with its parent, as a card that animates out
    // and back): the field still reads "Country", not an unnamed edit.
    vx_widget_set_visible(f.root, false);
    f.update();
    vx_widget_set_visible(f.root, true);
    f.update();
    VX_CHECK_STR(label(edit), "Country");
    key(f.win, VX_KEY_TAB, VX_MOD_SHIFT);
    key(f.win, VX_KEY_TAB);
    VX_CHECK(focused(f.win) == edit);

    // Typing filters by prefix and opens the suggestions.
    type_text(f.win, "U");
    VX_CHECK_EQ(vx_combo_box_suggestion_count(combo), 5U);
    VX_CHECK((state(n) & VX_A11Y_STATE_EXPANDED) != 0U);
    type_text(f.win, "n");
    VX_CHECK_EQ(vx_combo_box_suggestion_count(combo), 2U); // United Kingdom, United States
    VX_CHECK_STR(text_of(combo), "Un");
    VX_CHECK(c.change >= 2);
    std::vector<vx_a11y_node *> opts = nodes(combo, VX_A11Y_ROLE_LIST_BOX_OPTION);
    size_t shown = 0;
    for (vx_a11y_node *o : opts) {
        if ((state(o) & VX_A11Y_STATE_HIDDEN) == 0U) {
            ++shown;
        }
    }
    VX_CHECK_EQ(shown, 2U);
    VX_CHECK_EQ(nodes(combo, VX_A11Y_ROLE_LIST_BOX).size(), 1U);

    // Down highlights the first suggestion: the screen reader hears it.
    key(f.win, VX_KEY_DOWN);
    VX_CHECK_STR(label(focused(f.win)), "United Kingdom");
    VX_CHECK((state(focused(f.win)) & VX_A11Y_STATE_SELECTED) != 0U);
    key(f.win, VX_KEY_DOWN);
    VX_CHECK_STR(label(focused(f.win)), "United States");
    key(f.win, VX_KEY_UP);
    VX_CHECK_STR(label(focused(f.win)), "United Kingdom");
    key(f.win, VX_KEY_ENTER);
    VX_CHECK_STR(text_of(combo), "United Kingdom");
    VX_CHECK(vx_widget_get_value(combo) == 2.0);
    VX_CHECK((state(n) & VX_A11Y_STATE_EXPANDED) == 0U);
    VX_CHECK(focused(f.win) == edit);
    VX_CHECK_STR(value(n), "United Kingdom");

    // Enter with the popup closed submits the text.
    key(f.win, VX_KEY_ENTER);
    VX_CHECK_EQ(c.submit, 1);

    // Alt+Down shows every item; Escape closes without changing the text.
    key(f.win, VX_KEY_DOWN, VX_MOD_ALT);
    VX_CHECK((state(n) & VX_A11Y_STATE_EXPANDED) != 0U);
    VX_CHECK_EQ(vx_combo_box_suggestion_count(combo), 6U);
    key(f.win, VX_KEY_ESCAPE);
    VX_CHECK((state(n) & VX_A11Y_STATE_EXPANDED) == 0U);
    VX_CHECK_STR(text_of(combo), "United Kingdom");
    VX_CHECK(f.focus() != nullptr);

    // Free text: value -1.
    vx_widget_set_text(combo, "Atlantis");
    f.update();
    VX_CHECK(vx_widget_get_value(combo) == -1.0);
    vx_widget_set_text(combo, "germany");
    VX_CHECK(vx_widget_get_value(combo) == -1.0); // the value needs the exact item
    vx_widget_set_text(combo, "Germany");
    VX_CHECK(vx_widget_get_value(combo) == 4.0);
    vx_widget_set_value(combo, 0.0);
    VX_CHECK_STR(text_of(combo), "Uzbekistan");

    // Contains completion.
    VX_CHECK_EQ(vx_combo_box_set_completion(combo, VX_COMBO_CONTAINS), VX_OK);
    vx_widget_set_text(combo, "");
    f.update();
    type_text(f.win, "stan");
    VX_CHECK_EQ(vx_combo_box_suggestion_count(combo), 1U);
    a11y_do(f.win, opts.empty() ? n : nodes(combo, VX_A11Y_ROLE_LIST_BOX_OPTION)[0], VX_A11Y_ACTION_CLICK);
    VX_CHECK_STR(text_of(combo), "Uzbekistan");
    key(f.win, VX_KEY_TAB);
    VX_CHECK(f.focus() == after);
    VX_CHECK_EQ(vx_combo_box_set_completion(after, VX_COMBO_NONE), VX_ERROR_INVALID_ARGUMENT);
}

void test_calendar() {
    Fixture f;
    vx_app_set_locale(f.app, "en-US");
    vx_widget *cal = create(f.root, VX_WIDGET_CALENDAR);
    Counter c;
    connect(cal, VX_WIDGET_ON_CHANGE, &c);
    connect(cal, VX_WIDGET_ON_ACTIVATE, &c);
    VX_CHECK_EQ(vx_date_picker_set_date(cal, 2026, 3, 18), VX_OK); // a Wednesday
    f.update();
    c.change = 0;
    vx_a11y_node *n = vx_widget_a11y_node(cal);
    VX_CHECK_EQ(role(n), static_cast<uint32_t>(VX_A11Y_ROLE_GROUP));
    VX_CHECK_STR(label(n), "March 2026");
    std::vector<vx_a11y_node *> grid = nodes(cal, VX_A11Y_ROLE_GRID);
    VX_CHECK_EQ(grid.size(), 1U);
    VX_CHECK_EQ(nodes(cal, VX_A11Y_ROLE_GRID_CELL).size(), 42U);
    VX_CHECK_EQ(nodes(cal, VX_A11Y_ROLE_BUTTON).size(), 2U); // previous / next month

    key(f.win, VX_KEY_TAB);
    VX_CHECK(f.focus() == cal);
    vx_a11y_node *cell = focused(f.win);
    VX_CHECK_EQ(role(cell), static_cast<uint32_t>(VX_A11Y_ROLE_GRID_CELL));
    VX_CHECK_STR(label(cell), "Wednesday, March 18, 2026");
    VX_CHECK((state(cell) & VX_A11Y_STATE_SELECTED) != 0U);
    uint32_t row = 0;
    uint32_t col = 0;
    vx_a11y_node_get_table_index(cell, &row, &col);
    VX_CHECK_EQ(col, 3U); // Sunday first in en-US

    key(f.win, VX_KEY_RIGHT);
    VX_CHECK_STR(label(focused(f.win)), "Thursday, March 19, 2026");
    key(f.win, VX_KEY_DOWN);
    VX_CHECK_STR(label(focused(f.win)), "Thursday, March 26, 2026");
    key(f.win, VX_KEY_HOME);
    VX_CHECK_STR(label(focused(f.win)), "Sunday, March 22, 2026");
    key(f.win, VX_KEY_END);
    VX_CHECK_STR(label(focused(f.win)), "Saturday, March 28, 2026");
    key(f.win, VX_KEY_PAGE_DOWN);
    VX_CHECK_STR(label(focused(f.win)), "Tuesday, April 28, 2026");
    VX_CHECK_STR(label(n), "April 2026");
    key(f.win, VX_KEY_PAGE_UP, VX_MOD_SHIFT);
    VX_CHECK_STR(label(focused(f.win)), "Monday, April 28, 2025");
    key(f.win, VX_KEY_PAGE_DOWN, VX_MOD_SHIFT);
    VX_CHECK_EQ(c.change, 0); // moving is not choosing
    key(f.win, VX_KEY_SPACE);
    VX_CHECK_EQ(c.change, 1);
    int32_t y = 0;
    uint32_t m = 0;
    uint32_t d = 0;
    vx_date_picker_get_date(cal, &y, &m, &d);
    VX_CHECK(y == 2026 && m == 4 && d == 28);
    key(f.win, VX_KEY_LEFT);
    key(f.win, VX_KEY_ENTER);
    VX_CHECK_EQ(c.activate, 1);
    vx_date_picker_get_date(cal, &y, &m, &d);
    VX_CHECK(y == 2026 && m == 4 && d == 27);
    // January 31 + one month: the last day of February.
    vx_date_picker_set_date(cal, 2026, 1, 31);
    f.update();
    key(f.win, VX_KEY_PAGE_DOWN);
    VX_CHECK_STR(label(focused(f.win)), "Saturday, February 28, 2026");

    // A range: dates outside are disabled and cannot be chosen.
    const double lo = vx_widget_get_value(cal) - 2.0;
    vx_widget_set_range(cal, lo, lo + 10.0, 0.0);
    f.update();
    for (int i = 0; i < 5; ++i) {
        key(f.win, VX_KEY_LEFT);
    }
    VX_CHECK(vx_widget_get_value(cal) >= lo);
    key(f.win, VX_KEY_ENTER);
    VX_CHECK(vx_widget_get_value(cal) >= lo);

    // Locale: German labels, Monday first.
    vx_widget_set_range(cal, -1e9, 1e9, 0.0);
    vx_date_picker_set_date(cal, 2026, 3, 18);
    vx_app_set_locale(f.app, "de");
    f.update();
    VX_CHECK_STR(label(n), "März 2026");
    cell = focused(f.win);
    VX_CHECK_STR(label(cell), "Mittwoch, 18. März 2026");
    vx_a11y_node_get_table_index(cell, &row, &col);
    VX_CHECK_EQ(col, 2U);
    // A screen reader click chooses a day.
    std::vector<vx_a11y_node *> cells = nodes(cal, VX_A11Y_ROLE_GRID_CELL);
    a11y_do(f.win, cells[20], VX_A11Y_ACTION_CLICK);
    VX_CHECK((state(cells[20]) & VX_A11Y_STATE_SELECTED) != 0U);
}

void test_kinds_and_errors() {
    Fixture f;
    for (uint32_t k = VX_WIDGET_TOOLBAR; k <= VX_WIDGET_CALENDAR; ++k) {
        vx_widget *w = nullptr;
        VX_CHECK_EQ(vx_widget_create(f.root, k, &w), VX_OK);
        VX_CHECK(w != nullptr && vx_widget_get_kind(w) == k);
        VX_CHECK(vx_widget_a11y_node(w) != nullptr);
    }
    vx_widget *w = nullptr;
    VX_CHECK(vx_widget_create(f.root, VX_WIDGET_CALENDAR + 1U, &w) != VX_OK);
    f.update();
    // Painting every kind leaves only the spinner's clock running.
    VX_CHECK_EQ(stats_of(f.app).animations, 1U);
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
    VX_TEST_MAIN_END();
}
