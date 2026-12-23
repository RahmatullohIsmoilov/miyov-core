// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// Framework mode (Layer 2): Phase 6 in one window, on the public headers
// and mv_app_run():
//
//   * widget pack 2: Toolbar, StatusBar, GroupBox, Card, Expander,
//     Accordion, Hyperlink, busy Spinner, Toast, Separator, an editable
//     ComboBox with autocomplete and a Calendar,
//   * animations and transitions (the toolbar's "Animate" fades and slides
//     a card; the details expander animates open), all ending with every
//     timer stopped,
//   * theming: accent presets and the desktop's accent (default), a named
//     "accent-card" style, a larger font,
//   * a 5,000-row model shown by a filtered table, with a combo box and a
//     row counter bound to it,
//   * localization: English, Deutsch, Français, Русский and O'zbek labels,
//     plurals and date / number formats switching live,
//   * print preview (Ctrl+P) of the table, and the widget inspector
//     (Ctrl+Shift+I).
//
// Usage: app_features_gallery [--frames N] [--startup] [--measure-idle S]
//                             [--measure-load S] [--chrome NAME]
//   --frames N         quit after N presented frames (CI smoke test)
//   --startup          exit as soon as the first frame is presented
//                      (bench_framework --startup times it)
//   --measure-idle S   after the first frame and a settle, idle S seconds,
//                      then print CPU, wakeups of all threads, private
//                      memory and pending timers; exit 3 if over budget
//                      (< 20 MB private, ~0% CPU, <= 1 wakeup per second,
//                      no timer left)
//   --measure-load S   first use everything with the keyboard (every
//                      widget, animations, theme and language switches,
//                      filtering, the print preview and the inspector),
//                      settle, then measure S seconds: private memory
//                      < 30 MB and the idle budgets again
//   --chrome NAME      macos | win11 | linux | native (default: per OS)

#include <miyov/miyov.h>
#include <miyov/testing.h>

#include "../common/process_probe.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

constexpr double kIdleMemoryBudgetMb = 20.0;
constexpr double kLoadMemoryBudgetMb = 30.0;
constexpr double kIdleCpuBudget = 0.005;
constexpr double kWakeupsPerSecond = 1.0;
constexpr const char *kTitle = "MiyovUI App Features";
constexpr uint32_t kRows = 5000;

struct Options {
    long frames = -1;
    bool startup = false;
    double measure_idle = 0.0;
    double measure_load = 0.0;
    uint32_t chrome = MV_CHROME_APP_DEFAULT;
};

struct Gallery {
    Options opt;
    mv_app *app = nullptr;
    mv_ui_window *win = nullptr;
    mv_widget *toolbar = nullptr;
    mv_widget *status = nullptr;
    mv_widget *count = nullptr;
    mv_widget *spinner = nullptr;
    mv_widget *toast = nullptr;
    mv_widget *accordion = nullptr;
    mv_widget *language = nullptr;
    mv_widget *country = nullptr;
    mv_widget *calendar = nullptr;
    mv_widget *details = nullptr;
    mv_widget *link = nullptr;
    mv_widget *card = nullptr;
    mv_widget *search = nullptr;
    mv_widget *table = nullptr;
    mv_widget *date_label = nullptr;
    mv_widget *money_label = nullptr;
    mv_model *model = nullptr;
    mv_signal *query = nullptr;
    int exit_code = 0;
    double cpu0 = 0.0;
    mv_probe::WakeupSnapshot wake0;
    Clock::time_point t0{};
    uint64_t frames0 = 0;
    uint64_t input0 = 0; // last_input_ns when the measurement began
    int attempts = 0;
    bool only_woken = false; // over budget by wakeups and nothing else
    int phase = 0;
};

Gallery *g_gallery = nullptr;

mv_widget *add(mv_widget *parent, uint32_t kind, const char *text = nullptr) {
    mv_widget *w = nullptr;
    if (mv_widget_create(parent, kind, &w) != MV_OK) {
        std::fprintf(stderr, "app_features_gallery: cannot create widget kind %u\n", kind);
        std::exit(1);
    }
    if (text != nullptr) {
        mv_widget_set_text(w, text);
    }
    return w;
}

// Text that follows the language (mv_widget_set_text_key).
mv_widget *add_key(mv_widget *parent, uint32_t kind, const char *msgid) {
    mv_widget *w = add(parent, kind);
    mv_widget_set_text_key(w, nullptr, msgid);
    return w;
}

void grow(mv_widget *w, float grow_factor) {
    mv_layout_style st{};
    st.struct_size = sizeof(st);
    mv_widget_get_layout_style(w, &st);
    st.flex_grow = grow_factor;
    st.align_self = MV_ALIGN_STRETCH;
    mv_widget_set_layout_style(w, &st);
}

// ---- translations ------------------------------------------------------------------------

struct Tr {
    const char *msgid;
    const char *de;
    const char *fr;
    const char *ru;
    const char *uz;
};

const Tr kStrings[] = {
    {"Animate", "Animieren", "Animer", "Анимация", "Animatsiya"},
    {"Accent", "Akzent", "Accent", "Акцент", "Urg'u"},
    {"Bigger text", "Größerer Text", "Texte plus grand", "Крупнее", "Kattaroq matn"},
    {"Notify", "Benachrichtigen", "Notifier", "Уведомить", "Xabar berish"},
    {"Print", "Drucken", "Imprimer", "Печать", "Chop etish"},
    {"Inspector", "Inspektor", "Inspecteur", "Инспектор", "Inspektor"},
    {"Settings", "Einstellungen", "Paramètres", "Настройки", "Sozlamalar"},
    {"Language", "Sprache", "Langue", "Язык", "Til"},
    {"Appearance", "Darstellung", "Apparence", "Оформление", "Ko'rinish"},
    {"About", "Über", "À propos", "О программе", "Dastur haqida"},
    {"Shipping", "Versand", "Livraison", "Доставка", "Yetkazish"},
    {"Country", "Land", "Pays", "Страна", "Mamlakat"},
    {"Delivery date", "Lieferdatum", "Date de livraison", "Дата доставки", "Yetkazish sanasi"},
    {"Details", "Details", "Détails", "Подробности", "Tafsilotlar"},
    {"Gift wrap", "Geschenkverpackung", "Emballage cadeau", "Подарочная упаковка", "Sovg'a o'rami"},
    {"Express", "Express", "Express", "Экспресс", "Tezkor"},
    {"Project website", "Projektwebsite", "Site du projet", "Сайт проекта", "Loyiha sayti"},
    {"Files", "Dateien", "Fichiers", "Файлы", "Fayllar"},
    {"Filter files", "Dateien filtern", "Filtrer les fichiers", "Фильтр файлов", "Fayllarni saralash"},
    {"Ready", "Bereit", "Prêt", "Готово", "Tayyor"},
    {"Saved", "Gespeichert", "Enregistré", "Сохранено", "Saqlandi"},
    {"Undo", "Rückgängig", "Annuler", "Отменить", "Bekor qilish"},
};

void load_translations(mv_app *app) {
    for (const Tr &t : kStrings) {
        mv_app_add_translation(app, "de", nullptr, t.msgid, t.de);
        mv_app_add_translation(app, "fr", nullptr, t.msgid, t.fr);
        mv_app_add_translation(app, "ru", nullptr, t.msgid, t.ru);
        mv_app_add_translation(app, "uz", nullptr, t.msgid, t.uz);
    }
    // Plurals in CLDR category order of each language.
    mv_app_add_plural_translation(app, "de", nullptr, "{n} file", "{n} files", "{n} Datei\0{n} Dateien\0");
    mv_app_add_plural_translation(app, "fr", nullptr, "{n} file", "{n} files",
                                  "{n} fichier\0{n} fichiers\0{n} fichiers\0");
    mv_app_add_plural_translation(app, "ru", nullptr, "{n} file", "{n} files",
                                  "{n} файл\0{n} файла\0{n} файлов\0{n} файла\0");
    mv_app_add_plural_translation(app, "uz", nullptr, "{n} file", "{n} files", "{n} fayl\0{n} fayl\0");
}

const char *const kLanguages[] = {"en", "de", "fr", "ru", "uz"};
// "Français" (the hex escape is split so that "a" is not read as a digit).
constexpr char kFrancais[] = "Fran\xC3\xA7" "ais";
const char *const kLanguageNames[] = {"English", "Deutsch", kFrancais,
                                      "\xD0\xA0\xD1\x83\xD1\x81\xD1\x81\xD0\xBA\xD0\xB8\xD0\xB9", "O'zbek"};

// Labels whose text is computed: the row count, the date and an amount.
void refresh_formats(Gallery &g) {
    const char *loc = mv_app_get_locale(g.app);
    char buf[128];
    mv_translate_plural(g.app, nullptr, "{n} file", "{n} files", static_cast<double>(mv_model_visible_count(g.model)),
                        buf, sizeof(buf));
    mv_widget_set_text(g.count, buf);
    mv_format_date(loc, static_cast<int64_t>(mv_widget_get_value(g.calendar)), MV_DATE_FULL, buf, sizeof(buf));
    mv_widget_set_text(g.date_label, buf);
    mv_format_currency(loc, 1234567.891, "EUR", -1, buf, sizeof(buf));
    mv_widget_set_text(g.money_label, buf);
}

// ---- callbacks --------------------------------------------------------------------------------

void on_language(mv_widget *w, uint32_t, void *) {
    Gallery &g = *g_gallery;
    const auto i = static_cast<size_t>(std::max(0.0, mv_widget_get_value(w)));
    mv_app_set_locale(g.app, kLanguages[std::min<size_t>(i, 4)]);
    refresh_formats(g);
}

void on_count(mv_signal *, void *) { refresh_formats(*g_gallery); }

void on_calendar(mv_widget *, uint32_t, void *) { refresh_formats(*g_gallery); }

void on_animate(mv_widget *, uint32_t, void *) {
    Gallery &g = *g_gallery;
    // Fade and slide the card out, then back in (transition), and pulse
    // the toolbar: three animations on one frame clock that stops after.
    mv_widget_set_visible(g.card, !mv_widget_is_visible(g.card));
    mv_widget_set_opacity(g.toolbar, 0.4f);
    mv_widget_animate(g.toolbar, MV_ANIMATE_OPACITY, 1.0, 400, MV_EASE_OUT, nullptr);
}

void on_accent(mv_widget *, uint32_t, void *) {
    static int next = 0;
    static const mv_color kAccents[] = {{0.85f, 0.20f, 0.45f, 1.0f}, {0.10f, 0.55f, 0.35f, 1.0f},
                                        {0.95f, 0.55f, 0.10f, 1.0f}};
    Gallery &g = *g_gallery;
    if (next == 3) {
        mv_app_set_accent_color(g.app, nullptr); // back to the desktop's accent
        next = 0;
    } else {
        mv_app_set_accent_color(g.app, &kAccents[next++]);
    }
}

void on_bigger(mv_widget *w, uint32_t, void *) {
    mv_app_set_font_size(g_gallery->app, mv_widget_get_value(w) != 0.0 ? 16.0f : 0.0f);
}

void on_notify(mv_widget *, uint32_t, void *) {
    Gallery &g = *g_gallery;
    mv_toast_set_action(g.toast, mv_tr(g.app, "Undo"));
    mv_toast_show(g.toast, mv_tr(g.app, "Saved"), 4000, false);
    mv_widget_set_text(g.status, mv_tr(g.app, "Saved"));
}

struct PageInk {
    mv_canvas *canvas;
    mv_color color;
};

void draw_glyphs(const mv_image_view *atlas, const mv_image_quad *quads, size_t count, void *userdata) {
    const auto *ink = static_cast<const PageInk *>(userdata);
    mv_canvas_draw_image_quads(ink->canvas, atlas, quads, count, ink->color);
}

// One line of text on a page: left-aligned at x, or right-aligned to x when
// `right` (the Size column). The text's box is centered on `mid_y`.
void page_text(mv_canvas *canvas, const mv_print_page_info *info, mv_font *font, const char *utf8, float x,
               float mid_y, bool right, mv_color color) {
    mv_text_layout_desc d{};
    d.struct_size = sizeof(d);
    d.utf8 = utf8;
    d.utf8_length = std::strlen(utf8);
    d.font = font;
    mv_text_layout *layout = nullptr;
    if (mv_text_layout_create(info->text, &d, &layout) != MV_OK) {
        return;
    }
    mv_text_metrics m{};
    mv_text_layout_get_metrics(layout, &m);
    const mv_point at{right ? x - m.width : x, mid_y - m.height / 2.0f};
    PageInk ink{canvas, color};
    mv_text_layout_draw(layout, at, info->scale, nullptr, draw_glyphs, &ink);
    mv_text_layout_destroy(layout);
}

bool draw_page(mv_canvas *canvas, const mv_print_page_info *info, void *) {
    Gallery &g = *g_gallery;
    // A banner with the title and page number, then the table's visible rows,
    // 40 a page: name, folder and size on a light band each. The bands start
    // at the content's left edge and the text 6 pt in, so a column of pixels
    // just inside that edge crosses one banner and one band per row (the
    // native checks count them, on screen and in the PDF).
    const mv_rect &c = info->content;
    const mv_rect banner{c.x, c.y, c.width, 24.0f};
    mv_canvas_fill_rect(canvas, &banner, mv_color{0.15f, 0.35f, 0.75f, 1.0f});
    mv_font_desc fd{};
    fd.struct_size = sizeof(fd);
    fd.size = 9.0f;
    mv_font *font = nullptr;
    mv_font_desc bold = fd;
    bold.size = 11.0f;
    bold.weight = MV_FONT_WEIGHT_SEMIBOLD;
    mv_font *title = nullptr;
    if (info->text != nullptr) {
        mv_font_create(info->text, &fd, &font);
        mv_font_create(info->text, &bold, &title);
    }
    const mv_color white{1.0f, 1.0f, 1.0f, 1.0f};
    const mv_color ink{0.10f, 0.14f, 0.25f, 1.0f};
    if (title != nullptr) {
        char head[160];
        std::snprintf(head, sizeof(head), "%s \xE2\x80\x94 %s", mv_tr(g.app, "Files"), kTitle);
        page_text(canvas, info, title, head, c.x + 6.0f, c.y + 12.0f, false, white);
        char number[64];
        std::snprintf(number, sizeof(number), "%u / %u", info->page + 1U, info->page_count);
        page_text(canvas, info, title, number, c.x + c.width - 6.0f, c.y + 12.0f, true, white);
    }
    const size_t first = static_cast<size_t>(info->page) * 40U;
    const size_t n = mv_model_visible_count(g.model);
    for (size_t i = first; i < std::min(n, first + 40U); ++i) {
        const float y = c.y + 32.0f + static_cast<float>(i - first) * 16.0f;
        const mv_rect band{c.x, y, c.width, 12.0f};
        mv_canvas_fill_rect(canvas, &band, mv_color{0.90f, 0.92f, 0.97f, 1.0f});
        if (font == nullptr) {
            continue;
        }
        const uint32_t row = mv_model_visible_at(g.model, i);
        char cells[3][96] = {};
        for (uint32_t col = 0; col < 3; ++col) {
            mv_model_get_cell(g.model, row, col, cells[col], sizeof(cells[col]));
        }
        const float mid = y + 6.0f;
        page_text(canvas, info, font, cells[0], c.x + 6.0f, mid, false, ink);
        page_text(canvas, info, font, cells[1], c.x + c.width * 0.45f, mid, false, ink);
        page_text(canvas, info, font, cells[2], c.x + c.width - 6.0f, mid, true, ink);
    }
    if (title != nullptr) {
        mv_font_destroy(title);
    }
    if (font != nullptr) {
        mv_font_destroy(font);
    }
    return true;
}

bool on_print(mv_ui_window *win, uint32_t, void *) {
    Gallery &g = *g_gallery;
    mv_ui_print_desc d{};
    d.struct_size = sizeof(d);
    d.title = kTitle;
    d.page_count = static_cast<uint32_t>(std::max<size_t>(1U, (mv_model_visible_count(g.model) + 39U) / 40U));
    d.page_count = std::min<uint32_t>(d.page_count, 20U);
    d.draw_page = draw_page;
    mv_ui_print_preview(win, &d, nullptr);
    return true;
}

void on_print_button(mv_widget *, uint32_t, void *) { on_print(g_gallery->win, 0, nullptr); }

void on_inspector(mv_widget *, uint32_t, void *) {
    if (mv_ui_inspector_close(g_gallery->app) != MV_OK) {
        mv_ui_inspector_open(g_gallery->win, nullptr);
    }
}

// ---- the window ------------------------------------------------------------------------------------

const char *const kFolders[] = {"src", "include", "docs", "tests", "examples", "assets", "tools", "bindings"};
const char *const kExtensions[] = {".cpp", ".h", ".md", ".py", ".png", ".json"};

void build(Gallery &g) {
    mv_widget *root = mv_ui_window_root(g.win);
    {
        mv_layout_style st{};
        st.struct_size = sizeof(st);
        mv_widget_get_layout_style(root, &st);
        st.align_items = MV_ALIGN_STRETCH;
        st.row_gap = 0.0f;
        mv_widget_set_layout_style(root, &st);
    }
    // Toolbar.
    g.toolbar = add(root, MV_WIDGET_TOOLBAR);
    mv_widget_set_accessible_label(g.toolbar, "Main");
    mv_widget_connect(add_key(g.toolbar, MV_WIDGET_BUTTON, "Animate"), MV_WIDGET_EVENT_ACTIVATE, on_animate, nullptr,
                      nullptr);
    mv_widget_connect(add_key(g.toolbar, MV_WIDGET_BUTTON, "Accent"), MV_WIDGET_EVENT_ACTIVATE, on_accent, nullptr,
                      nullptr);
    mv_widget_connect(add_key(g.toolbar, MV_WIDGET_TOGGLE, "Bigger text"), MV_WIDGET_EVENT_CHANGE, on_bigger, nullptr,
                      nullptr);
    add(g.toolbar, MV_WIDGET_SEPARATOR);
    mv_widget_connect(add_key(g.toolbar, MV_WIDGET_BUTTON, "Notify"), MV_WIDGET_EVENT_ACTIVATE, on_notify, nullptr,
                      nullptr);
    mv_widget_connect(add_key(g.toolbar, MV_WIDGET_BUTTON, "Print"), MV_WIDGET_EVENT_ACTIVATE, on_print_button, nullptr,
                      nullptr);
    mv_widget_connect(add_key(g.toolbar, MV_WIDGET_BUTTON, "Inspector"), MV_WIDGET_EVENT_ACTIVATE, on_inspector, nullptr,
                      nullptr);

    mv_widget *body = add(root, MV_WIDGET_ROW);
    grow(body, 1.0f);
    {
        mv_layout_style st{};
        st.struct_size = sizeof(st);
        mv_widget_get_layout_style(body, &st);
        st.align_items = MV_ALIGN_STRETCH;
        st.column_gap = 12.0f;
        st.padding = mv_edges{12.0f, 12.0f, 12.0f, 12.0f};
        mv_widget_set_layout_style(body, &st);
    }

    // Left: settings accordion.
    mv_widget *left = add(body, MV_WIDGET_COLUMN);
    mv_widget_set_size(left, 260.0f, 0.0f);
    g.accordion = add(left, MV_WIDGET_ACCORDION);
    mv_widget *lang = nullptr;
    mv_accordion_add_section(g.accordion, nullptr, &lang);
    mv_widget_set_text_key(lang, nullptr, "Language");
    g.language = add(lang, MV_WIDGET_DROPDOWN);
    mv_widget_set_accessible_label(g.language, "Language");
    for (const char *n : kLanguageNames) {
        mv_widget_add_item(g.language, n);
    }
    mv_widget_set_value(g.language, 0.0);
    mv_widget_connect(g.language, MV_WIDGET_EVENT_CHANGE, on_language, nullptr, nullptr);
    g.date_label = add(lang, MV_WIDGET_LABEL);
    g.money_label = add(lang, MV_WIDGET_LABEL);
    mv_widget *look = nullptr;
    mv_accordion_add_section(g.accordion, nullptr, &look);
    mv_widget_set_text_key(look, nullptr, "Appearance");
    add(look, MV_WIDGET_LABEL, "Follows the desktop's accent color unless you pick one.");
    mv_widget *about = nullptr;
    mv_accordion_add_section(g.accordion, nullptr, &about);
    mv_widget_set_text_key(about, nullptr, "About");
    g.link = add_key(about, MV_WIDGET_HYPERLINK, "Project website");
    mv_hyperlink_set_url(g.link, "https://github.com/rahmatullohismoilov/miyov-core");
    mv_widget_set_value(lang, 1.0);

    // Middle: a card (styled) with the shipping form.
    mv_widget *mid = add(body, MV_WIDGET_COLUMN);
    mv_widget_set_size(mid, 330.0f, 0.0f);
    mv_style *st = nullptr;
    if (mv_style_create(g.app, "accent-card", nullptr, &st) == MV_OK) {
        mv_style_set_number(st, "control.radius", 8.0f);
    }
    g.card = add_key(mid, MV_WIDGET_CARD, "Shipping");
    mv_widget_set_style_name(g.card, "accent-card");
    mv_widget_set_transition(g.card, MV_TRANSITION_SLIDE_UP, 220, MV_EASE_STANDARD);
    add_key(g.card, MV_WIDGET_LABEL, "Country");
    g.country = add(g.card, MV_WIDGET_COMBO_BOX);
    mv_widget_set_accessible_label(g.country, "Country");
    for (const char *c : {"Uzbekistan", "Ukraine", "United Kingdom", "United States", "Germany", "France",
                          "Kazakhstan", "Kyrgyzstan", "Tajikistan", "Turkey"}) {
        mv_widget_add_item(g.country, c);
    }
    add_key(g.card, MV_WIDGET_LABEL, "Delivery date");
    g.calendar = add(g.card, MV_WIDGET_CALENDAR);
    mv_widget_connect(g.calendar, MV_WIDGET_EVENT_CHANGE, on_calendar, nullptr, nullptr);
    g.details = add_key(g.card, MV_WIDGET_EXPANDER, "Details");
    mv_widget *opts = add(g.details, MV_WIDGET_GROUP_BOX);
    mv_widget_set_text_key(opts, nullptr, "Shipping");
    add_key(opts, MV_WIDGET_CHECKBOX, "Gift wrap");
    add_key(opts, MV_WIDGET_CHECKBOX, "Express");

    // Right: the filtered table on a model.
    mv_widget *right = add(body, MV_WIDGET_COLUMN);
    grow(right, 1.0f);
    mv_widget *head = add(right, MV_WIDGET_ROW);
    add_key(head, MV_WIDGET_LABEL, "Files");
    g.spinner = add(head, MV_WIDGET_SPINNER, "Indexing");
    mv_widget_set_value(g.spinner, 0.0); // idle: not busy, no animation clock
    g.search = add(right, MV_WIDGET_TEXT_INPUT);
    mv_widget_set_placeholder(g.search, mv_tr(g.app, "Filter files"));
    mv_widget_set_accessible_label(g.search, "Filter files");
    mv_signal_create_text(g.app, "", &g.query);
    mv_widget_bind(g.search, MV_WIDGET_PROP_TEXT, g.query);
    mv_model_create(g.app, 3, &g.model);
    mv_model_set_column_title(g.model, 0, "Name");
    mv_model_set_column_title(g.model, 1, "Folder");
    mv_model_set_column_title(g.model, 2, "Size");
    for (uint32_t i = 0; i < kRows; ++i) {
        char name[64];
        char size[32];
        std::snprintf(name, sizeof(name), "file_%04u%s", i, kExtensions[i % 6]);
        std::snprintf(size, sizeof(size), "%u", (i * 7919U) % 100000U);
        const char *cells[3] = {name, kFolders[i % 8], size};
        mv_model_insert_row(g.model, 0, SIZE_MAX, cells, 3, nullptr);
    }
    mv_model_set_filter(g.model, g.query, -1);
    g.table = add(right, MV_WIDGET_TABLE);
    grow(g.table, 1.0f);
    mv_widget_set_model(g.table, g.model);
    mv_signal_subscribe(mv_model_count_signal(g.model), on_count, nullptr, nullptr);

    // Status bar with fields.
    g.status = add(root, MV_WIDGET_STATUS_BAR);
    mv_widget_set_text_key(g.status, nullptr, "Ready");
    g.count = add(g.status, MV_WIDGET_LABEL);
    add(g.status, MV_WIDGET_SEPARATOR);
    add(g.status, MV_WIDGET_LABEL, "Phase 6");
    g.toast = add(root, MV_WIDGET_TOAST);

    mv_ui_window_add_shortcut(g.win, MV_KEY_P, MV_MOD_CTRL, on_print, nullptr, nullptr);
    mv_app_set_inspector_shortcut(g.app, true);
    refresh_formats(g);
}

// ---- measuring -----------------------------------------------------------------------------------

uint64_t frames_presented(Gallery &g) {
    mv_ui_frame_stats st{};
    st.struct_size = sizeof(st);
    mv_ui_window_get_frame_stats(g.win, &st);
    return st.frames;
}

void key(mv_ui_window *w, uint32_t keycode, uint32_t mods = 0) {
    mv_event e{};
    e.struct_size = sizeof(e);
    e.type = MV_EVENT_KEY;
    e.data.key.keycode = keycode;
    e.data.key.modifiers = mods;
    e.data.key.pressed = true;
    mv_ui_window_dispatch_event(w, &e);
    e.data.key.pressed = false;
    mv_ui_window_dispatch_event(w, &e);
    mv_ui_window_update(w);
}

void type(mv_ui_window *w, const char *text) {
    for (const char *c = text; *c != '\0'; ++c) {
        mv_event e{};
        e.struct_size = sizeof(e);
        e.type = MV_EVENT_TEXT_INPUT;
        e.data.text.utf8[0] = *c;
        mv_ui_window_dispatch_event(w, &e);
        mv_ui_window_update(w);
    }
}

// Everything, with the keyboard, the way a person would.
void exercise(Gallery &g) {
    mv_ui_window *w = g.win;
    mv_widget *first = mv_widget_child_at(g.toolbar, 0);
    mv_widget_focus(first);
    for (int i = 0; i < 2; ++i) { // Animate: out and back in
        key(w, MV_KEY_ENTER);
        mv_app_advance_animations(g.app, 500);
    }
    key(w, MV_KEY_RIGHT); // Accent, four times round the presets
    for (int i = 0; i < 4; ++i) {
        key(w, MV_KEY_ENTER);
    }
    key(w, MV_KEY_RIGHT); // Bigger text on and off
    key(w, MV_KEY_SPACE);
    key(w, MV_KEY_SPACE);
    key(w, MV_KEY_RIGHT); // Notify, then F6 to the toast and Escape
    key(w, MV_KEY_ENTER);
    mv_app_advance_animations(g.app, 500);
    key(w, MV_KEY_F6);
    key(w, MV_KEY_ESCAPE);
    mv_app_advance_animations(g.app, 500);
    // Languages: each one, then English again.
    for (int i = 4; i >= 0; --i) {
        mv_widget_set_value(g.language, static_cast<double>(i));
        mv_ui_window_update(w);
    }
    // Accordion sections with the arrows.
    mv_widget_focus(mv_widget_child_at(g.accordion, 0));
    for (int i = 0; i < 3; ++i) {
        key(w, MV_KEY_SPACE);
        key(w, MV_KEY_DOWN);
    }
    mv_app_advance_animations(g.app, 500);
    // Combo box: type, pick a suggestion.
    mv_widget_focus(g.country);
    type(w, "U");
    key(w, MV_KEY_DOWN);
    key(w, MV_KEY_DOWN);
    key(w, MV_KEY_ENTER);
    // Calendar: a few weeks and months, choose.
    mv_widget_focus(g.calendar);
    for (uint32_t k : {MV_KEY_RIGHT, MV_KEY_DOWN, MV_KEY_PAGE_DOWN, MV_KEY_PAGE_DOWN, MV_KEY_END, MV_KEY_HOME}) {
        key(w, k);
    }
    key(w, MV_KEY_ENTER);
    // Details expander.
    mv_widget_focus(g.details);
    key(w, MV_KEY_SPACE);
    mv_app_advance_animations(g.app, 500);
    key(w, MV_KEY_SPACE);
    mv_app_advance_animations(g.app, 500);
    // Filter the table, page it, clear the filter.
    mv_widget_focus(g.search);
    type(w, "_00");
    mv_widget_focus(g.table);
    for (int i = 0; i < 5; ++i) {
        key(w, MV_KEY_PAGE_DOWN);
    }
    key(w, MV_KEY_END, MV_MOD_CTRL);
    mv_signal_set_text(g.query, "");
    mv_model_sort(g.model, 2, true);
    mv_model_sort(g.model, -1, false);
    mv_ui_window_update(w);
    // The spinner while "indexing".
    mv_widget_set_value(g.spinner, 1.0);
    mv_ui_window_update(w);
    mv_app_advance_animations(g.app, 300);
    mv_widget_set_value(g.spinner, 0.0);
    // Print preview: page through, close.
    mv_ui_window *before[16] = {};
    const size_t n_before = std::min<size_t>(16U, mv_app_window_count(g.app));
    for (size_t i = 0; i < n_before; ++i) {
        before[i] = mv_app_window_at(g.app, i);
    }
    key(w, MV_KEY_P, MV_MOD_CTRL);
    for (size_t i = 0; i < mv_app_window_count(g.app); ++i) {
        mv_ui_window *pw = mv_app_window_at(g.app, i);
        if (std::find(before, before + n_before, pw) == before + n_before) {
            key(pw, MV_KEY_PAGE_DOWN);
            key(pw, MV_KEY_PAGE_DOWN);
            key(pw, MV_KEY_ESCAPE);
            break;
        }
    }
    // Inspector: open, select something, close.
    key(w, MV_KEY_I, MV_MOD_CTRL | MV_MOD_SHIFT);
    mv_ui_inspector_select(g.app, g.calendar);
    key(w, MV_KEY_I, MV_MOD_CTRL | MV_MOD_SHIFT);
    mv_app_advance_animations(g.app, 1000);
    mv_widget_focus(first);
    mv_ui_window_update(w);
}

double settle_seconds() {
    double release = 10.0;
    std::string env;
#if defined(_MSC_VER)
    char *value = nullptr;
    size_t length = 0;
    if (_dupenv_s(&value, &length, "MIYOV_GPU_IDLE_RELEASE_SECONDS") == 0 && value != nullptr) {
        env = value;
    }
    std::free(value);
#else
    if (const char *value = std::getenv("MIYOV_GPU_IDLE_RELEASE_SECONDS")) {
        env = value;
    }
#endif
    if (env == "off") {
        release = -1.0;
    } else if (!env.empty()) {
        release = std::strtod(env.c_str(), nullptr);
    }
    return std::max(2.0, release + 1.5);
}

double wakeups_between(const mv_probe::WakeupSnapshot &a, const mv_probe::WakeupSnapshot &b) {
    if (!a.ok || !b.ok) {
        return 0.0;
    }
#if defined(_WIN32)
    uint64_t sum = 0;
    for (const auto &t : b.threads) {
        uint64_t before = 0;
        for (const auto &o : a.threads) {
            if (o.id == t.id) {
                before = o.switches;
            }
        }
        sum += t.switches >= before ? t.switches - before : 0U;
    }
    return static_cast<double>(sum);
#else
    return b.total >= a.total ? static_cast<double>(b.total - a.total) : 0.0;
#endif
}

void begin_measure(Gallery &g) {
    mv_ui_frame_stats st{};
    st.struct_size = sizeof(st);
    mv_ui_window_get_frame_stats(g.win, &st);
    g.frames0 = st.frames;
    g.input0 = st.last_input_ns;
    g.cpu0 = mv_probe::process_cpu_seconds();
    g.wake0 = mv_probe::wakeup_snapshot(false);
    g.t0 = Clock::now();
}

// Input reached the window during the measurement (the real window on
// Windows sits under the person's cursor): it was not idle, so the numbers
// say nothing about the budget. Returns true when that happened.
bool input_during_measure(Gallery &g) {
    mv_ui_frame_stats st{};
    st.struct_size = sizeof(st);
    mv_ui_window_get_frame_stats(g.win, &st);
    return st.last_input_ns != g.input0;
}

bool end_measure(Gallery &g, double memory_budget_mb, const char *what) {
    const double secs = std::chrono::duration<double>(Clock::now() - g.t0).count();
    const double cpu = (mv_probe::process_cpu_seconds() - g.cpu0) / secs;
    const mv_probe::WakeupSnapshot wake1 = mv_probe::wakeup_snapshot(true);
    const double wakes = wakeups_between(g.wake0, wake1) - 1.0; // the timer that ends this measurement
    double shared = 0.0;
    const double mem = mv_probe::resident_mb(&shared);
    const double per_s = std::max(0.0, wakes) / secs;
    mv_app_stats s{};
    s.struct_size = sizeof(s);
    mv_app_get_stats(g.app, &s);
    // The timer ending this measurement is the only one allowed.
    const uint32_t timers = s.timers > 0U ? s.timers - 1U : 0U;
    std::printf("%s: %.1f s, CPU %.2f%%, wakeups %.2f/s, private memory %.1f MB (budget %.0f MB), "
                "shared %.1f MB, timers %u, animations %u, animation frames %llu\n",
                what, secs, cpu * 100.0, per_s, mem, memory_budget_mb, shared, timers, s.animations,
                static_cast<unsigned long long>(s.animation_frames));
    const bool ok = mem >= 0.0 && mem < memory_budget_mb && cpu <= kIdleCpuBudget && per_s <= kWakeupsPerSecond &&
                    timers == 0U && s.animations == 0U;
    if (!ok) {
        std::printf("  memory read from the disk %llu times\n",
                    static_cast<unsigned long long>(wake1.page_reads - g.wake0.page_reads));
        for (const auto &t : wake1.threads) {
            uint64_t before = 0;
            for (const auto &b : g.wake0.threads) {
                if (b.id == t.id) {
                    before = b.switches;
                }
            }
            std::printf("  thread %lu %-20s wakeups %llu\n", t.id, t.name.c_str(),
                        static_cast<unsigned long long>(t.switches >= before ? t.switches - before : 0U));
        }
    }
    if (!ok) {
        mv_ui_frame_stats st{};
        st.struct_size = sizeof(st);
        mv_ui_window_get_frame_stats(g.win, &st);
        std::printf("  during the measurement: %llu frame(s) presented, %s\n",
                    static_cast<unsigned long long>(st.frames - g.frames0),
                    st.last_input_ns != g.input0 ? "mouse or keyboard input on the window (it was not idle)"
                                                 : "no mouse or keyboard input");
    }
    g.only_woken = !ok && mem >= 0.0 && mem < memory_budget_mb && cpu <= kIdleCpuBudget && timers == 0U &&
                   s.animations == 0U;
    std::printf("%s\n", ok ? "PASS" : "FAIL: over budget");
    return ok;
}

// MIYOV_STARTUP_TRACE=1: the framework lists its start-up steps on stderr
// at the first frame; --startup adds the moment the process exits.
bool startup_trace_on() {
    std::string env;
#if defined(_MSC_VER)
    char *value = nullptr;
    size_t length = 0;
    if (_dupenv_s(&value, &length, "MIYOV_STARTUP_TRACE") == 0 && value != nullptr) {
        env = value;
    }
    std::free(value);
#else
    if (const char *value = std::getenv("MIYOV_STARTUP_TRACE")) {
        env = value;
    }
#endif
    return !env.empty() && env != "0";
}

void poll(mv_app *app, void *) {
    Gallery &g = *g_gallery;
    const uint64_t frames = frames_presented(g);
    if (frames == 0) {
        return;
    }
    if (g.opt.startup) {
        if (startup_trace_on()) {
            std::fprintf(stderr, "  %8.1f           exit (--startup)\n", mv_process_uptime_ms());
            std::fflush(stderr);
        }
        std::fflush(stdout);
        std::_Exit(0); // the benchmark times process start to here
    }
    if (g.opt.frames >= 0) {
        if (frames >= static_cast<uint64_t>(g.opt.frames)) {
            mv_app_quit(app, 0);
        } else {
            key(g.win, MV_KEY_TAB); // nothing animates: move focus to present the next frame
        }
    }
}

void measure_step(mv_app *app, void *) {
    Gallery &g = *g_gallery;
    const bool load = g.opt.measure_load > 0.0;
    if (g.phase == 0) {
        if (load) {
            exercise(g);
        }
        g.phase = 1;
        mv_app_add_timer(app, static_cast<uint32_t>(settle_seconds() * 1000.0), 0, measure_step, nullptr, nullptr);
        return;
    }
    if (g.phase == 1) {
        g.phase = 2;
        begin_measure(g);
        const double secs = load ? g.opt.measure_load : g.opt.measure_idle;
        mv_app_add_timer(app, static_cast<uint32_t>(secs * 1000.0), 0, measure_step, nullptr, nullptr);
        return;
    }
    if (input_during_measure(g) && ++g.attempts < 3) {
        // Not idle: someone used the mouse or keyboard on the window. Settle
        // and measure again (at most 3 times).
        std::printf("%s: mouse or keyboard input reached the window during the measurement; measuring again\n",
                    load ? "load" : "idle");
        g.phase = 1;
        mv_app_add_timer(app, static_cast<uint32_t>(settle_seconds() * 1000.0), 0, measure_step, nullptr, nullptr);
        return;
    }
    const bool ok = load ? end_measure(g, kLoadMemoryBudgetMb, "load") : end_measure(g, kIdleMemoryBudgetMb, "idle");
    if (g.only_woken && ++g.attempts < mv_probe::kIdleMeasurements) {
        std::printf("%s: too many wakeups and nothing else; measuring again\n", load ? "load" : "idle");
        std::fflush(stdout);
        g.phase = 1;
        mv_app_add_timer(app, static_cast<uint32_t>(settle_seconds() * 1000.0), 0, measure_step, nullptr, nullptr);
        return;
    }
    mv_app_quit(app, ok ? 0 : 3);
}

bool parse(int argc, char **argv, Options &o) {
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const bool has_next = i + 1 < argc;
        if (a == "--frames" && has_next) {
            o.frames = std::strtol(argv[++i], nullptr, 10);
        } else if (a == "--startup") {
            o.startup = true;
        } else if (a == "--measure-idle" && has_next) {
            o.measure_idle = std::strtod(argv[++i], nullptr);
        } else if (a == "--measure-load" && has_next) {
            o.measure_load = std::strtod(argv[++i], nullptr);
        } else if (a == "--chrome" && has_next) {
            const std::string c = argv[++i];
            o.chrome = c == "macos"   ? MV_CHROME_MACOS
                       : c == "win11" ? MV_CHROME_WIN11
                       : c == "linux" ? MV_CHROME_LINUX
                                      : MV_CHROME_NATIVE;
        } else {
            std::fprintf(stderr, "usage: app_features_gallery [--frames N] [--startup] [--measure-idle S] [--measure-load S] "
                                 "[--chrome macos|win11|linux|native]\n");
            return false;
        }
    }
    return true;
}

} // namespace

int main(int argc, char **argv) {
    Gallery g;
    if (!parse(argc, argv, g.opt)) {
        return 2;
    }
    g_gallery = &g;
    mv_app_desc ad{};
    ad.struct_size = sizeof(ad);
    ad.name = kTitle;
#if defined(_WIN32)
    ad.chrome = MV_CHROME_WIN11;
#elif defined(__APPLE__)
    ad.chrome = MV_CHROME_MACOS;
#else
    ad.chrome = MV_CHROME_LINUX;
#endif
    if (mv_app_create(&ad, &g.app) != MV_OK) {
        std::fprintf(stderr, "app_features_gallery: mv_app_create failed\n");
        return 1;
    }
    load_translations(g.app);
    mv_app_set_source_language(g.app, "en"); // the msgids: read with an English voice
    mv_app_set_locale(g.app, "en");
    mv_ui_window_desc wd{};
    wd.struct_size = sizeof(wd);
    wd.title = kTitle;
    wd.width = 1100;
    wd.height = 760;
    wd.flags = MV_WINDOW_RESIZABLE;
    wd.chrome = g.opt.chrome;
    if (mv_ui_window_create(g.app, &wd, &g.win) != MV_OK) {
        std::fprintf(stderr, "app_features_gallery: cannot create the window\n");
        mv_app_destroy(g.app);
        return 1;
    }
    build(g);
    if (g.opt.frames >= 0 || g.opt.startup) {
        mv_app_add_timer(g.app, 1, 1, poll, nullptr, nullptr);
    }
    if (g.opt.measure_idle > 0.0 || g.opt.measure_load > 0.0) {
        mv_app_add_timer(g.app, 300, 0, measure_step, nullptr, nullptr);
    }
    const int32_t code = mv_app_run(g.app);
    mv_app_destroy(g.app);
    return code;
}
