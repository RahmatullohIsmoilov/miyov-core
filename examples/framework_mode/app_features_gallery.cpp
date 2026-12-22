// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// Framework mode (Layer 2): Phase 6 in one window, on the public headers
// and vx_app_run():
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

#include <vexel/vexel.h>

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
constexpr const char *kTitle = "VexelUI App Features";
constexpr uint32_t kRows = 5000;

struct Options {
    long frames = -1;
    bool startup = false;
    double measure_idle = 0.0;
    double measure_load = 0.0;
    uint32_t chrome = VX_CHROME_APP_DEFAULT;
};

struct Gallery {
    Options opt;
    vx_app *app = nullptr;
    vx_ui_window *win = nullptr;
    vx_widget *toolbar = nullptr;
    vx_widget *status = nullptr;
    vx_widget *count = nullptr;
    vx_widget *spinner = nullptr;
    vx_widget *toast = nullptr;
    vx_widget *accordion = nullptr;
    vx_widget *language = nullptr;
    vx_widget *country = nullptr;
    vx_widget *calendar = nullptr;
    vx_widget *details = nullptr;
    vx_widget *link = nullptr;
    vx_widget *card = nullptr;
    vx_widget *search = nullptr;
    vx_widget *table = nullptr;
    vx_widget *date_label = nullptr;
    vx_widget *money_label = nullptr;
    vx_model *model = nullptr;
    vx_signal *query = nullptr;
    int exit_code = 0;
    double cpu0 = 0.0;
    vx_probe::WakeupSnapshot wake0;
    Clock::time_point t0{};
    uint64_t frames0 = 0;
    uint64_t input0 = 0; // last_input_ns when the measurement began
    int attempts = 0;
    int phase = 0;
};

Gallery *g_gallery = nullptr;

vx_widget *add(vx_widget *parent, uint32_t kind, const char *text = nullptr) {
    vx_widget *w = nullptr;
    if (vx_widget_create(parent, kind, &w) != VX_OK) {
        std::fprintf(stderr, "app_features_gallery: cannot create widget kind %u\n", kind);
        std::exit(1);
    }
    if (text != nullptr) {
        vx_widget_set_text(w, text);
    }
    return w;
}

// Text that follows the language (vx_widget_set_text_key).
vx_widget *add_key(vx_widget *parent, uint32_t kind, const char *msgid) {
    vx_widget *w = add(parent, kind);
    vx_widget_set_text_key(w, nullptr, msgid);
    return w;
}

void grow(vx_widget *w, float grow_factor) {
    vx_layout_style st{};
    st.struct_size = sizeof(st);
    vx_widget_get_style(w, &st);
    st.flex_grow = grow_factor;
    st.align_self = VX_ALIGN_STRETCH;
    vx_widget_set_style(w, &st);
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

void load_translations(vx_app *app) {
    for (const Tr &t : kStrings) {
        vx_app_add_translation(app, "de", nullptr, t.msgid, t.de);
        vx_app_add_translation(app, "fr", nullptr, t.msgid, t.fr);
        vx_app_add_translation(app, "ru", nullptr, t.msgid, t.ru);
        vx_app_add_translation(app, "uz", nullptr, t.msgid, t.uz);
    }
    // Plurals in CLDR category order of each language.
    vx_app_add_plural_translation(app, "de", nullptr, "{n} file", "{n} files", "{n} Datei\0{n} Dateien\0");
    vx_app_add_plural_translation(app, "fr", nullptr, "{n} file", "{n} files",
                                  "{n} fichier\0{n} fichiers\0{n} fichiers\0");
    vx_app_add_plural_translation(app, "ru", nullptr, "{n} file", "{n} files",
                                  "{n} файл\0{n} файла\0{n} файлов\0{n} файла\0");
    vx_app_add_plural_translation(app, "uz", nullptr, "{n} file", "{n} files", "{n} fayl\0{n} fayl\0");
}

const char *const kLanguages[] = {"en", "de", "fr", "ru", "uz"};
// "Français" (the hex escape is split so that "a" is not read as a digit).
constexpr char kFrancais[] = "Fran\xC3\xA7" "ais";
const char *const kLanguageNames[] = {"English", "Deutsch", kFrancais,
                                      "\xD0\xA0\xD1\x83\xD1\x81\xD1\x81\xD0\xBA\xD0\xB8\xD0\xB9", "O'zbek"};

// Labels whose text is computed: the row count, the date and an amount.
void refresh_formats(Gallery &g) {
    const char *loc = vx_app_get_locale(g.app);
    char buf[128];
    vx_translate_plural(g.app, nullptr, "{n} file", "{n} files", static_cast<double>(vx_model_visible_count(g.model)),
                        buf, sizeof(buf));
    vx_widget_set_text(g.count, buf);
    vx_format_date(loc, static_cast<int64_t>(vx_widget_get_value(g.calendar)), VX_DATE_FULL, buf, sizeof(buf));
    vx_widget_set_text(g.date_label, buf);
    vx_format_currency(loc, 1234567.891, "EUR", -1, buf, sizeof(buf));
    vx_widget_set_text(g.money_label, buf);
}

// ---- callbacks --------------------------------------------------------------------------------

void on_language(vx_widget *w, uint32_t, void *) {
    Gallery &g = *g_gallery;
    const auto i = static_cast<size_t>(std::max(0.0, vx_widget_get_value(w)));
    vx_app_set_locale(g.app, kLanguages[std::min<size_t>(i, 4)]);
    refresh_formats(g);
}

void on_count(vx_signal *, void *) { refresh_formats(*g_gallery); }

void on_calendar(vx_widget *, uint32_t, void *) { refresh_formats(*g_gallery); }

void on_animate(vx_widget *, uint32_t, void *) {
    Gallery &g = *g_gallery;
    // Fade and slide the card out, then back in (transition), and pulse
    // the toolbar: three animations on one frame clock that stops after.
    vx_widget_set_visible(g.card, !vx_widget_is_visible(g.card));
    vx_widget_set_opacity(g.toolbar, 0.4f);
    vx_widget_animate(g.toolbar, VX_ANIMATE_OPACITY, 1.0, 400, VX_EASE_OUT, nullptr);
}

void on_accent(vx_widget *, uint32_t, void *) {
    static int next = 0;
    static const vx_color kAccents[] = {{0.85f, 0.20f, 0.45f, 1.0f}, {0.10f, 0.55f, 0.35f, 1.0f},
                                        {0.95f, 0.55f, 0.10f, 1.0f}};
    Gallery &g = *g_gallery;
    if (next == 3) {
        vx_app_set_accent_color(g.app, nullptr); // back to the desktop's accent
        next = 0;
    } else {
        vx_app_set_accent_color(g.app, &kAccents[next++]);
    }
}

void on_bigger(vx_widget *w, uint32_t, void *) {
    vx_app_set_font_size(g_gallery->app, vx_widget_get_value(w) != 0.0 ? 16.0f : 0.0f);
}

void on_notify(vx_widget *, uint32_t, void *) {
    Gallery &g = *g_gallery;
    vx_toast_set_action(g.toast, vx_tr(g.app, "Undo"));
    vx_toast_show(g.toast, vx_tr(g.app, "Saved"), 4000, false);
    vx_widget_set_text(g.status, vx_tr(g.app, "Saved"));
}

struct PageInk {
    vx_canvas *canvas;
    vx_color color;
};

void draw_glyphs(const vx_image_view *atlas, const vx_image_quad *quads, size_t count, void *userdata) {
    const auto *ink = static_cast<const PageInk *>(userdata);
    vx_canvas_draw_image_quads(ink->canvas, atlas, quads, count, ink->color);
}

// One line of text on a page: left-aligned at x, or right-aligned to x when
// `right` (the Size column). The text's box is centered on `mid_y`.
void page_text(vx_canvas *canvas, const vx_print_page_info *info, vx_font *font, const char *utf8, float x,
               float mid_y, bool right, vx_color color) {
    vx_text_layout_desc d{};
    d.struct_size = sizeof(d);
    d.utf8 = utf8;
    d.utf8_length = std::strlen(utf8);
    d.font = font;
    vx_text_layout *layout = nullptr;
    if (vx_text_layout_create(info->text, &d, &layout) != VX_OK) {
        return;
    }
    vx_text_metrics m{};
    vx_text_layout_get_metrics(layout, &m);
    const vx_point at{right ? x - m.width : x, mid_y - m.height / 2.0f};
    PageInk ink{canvas, color};
    vx_text_layout_draw(layout, at, info->scale, nullptr, draw_glyphs, &ink);
    vx_text_layout_destroy(layout);
}

bool draw_page(vx_canvas *canvas, const vx_print_page_info *info, void *) {
    Gallery &g = *g_gallery;
    // A banner with the title and page number, then the table's visible rows,
    // 40 a page: name, folder and size on a light band each. The bands start
    // at the content's left edge and the text 6 pt in, so a column of pixels
    // just inside that edge crosses one banner and one band per row (the
    // native checks count them, on screen and in the PDF).
    const vx_rect &c = info->content;
    const vx_rect banner{c.x, c.y, c.width, 24.0f};
    vx_canvas_fill_rect(canvas, &banner, vx_color{0.15f, 0.35f, 0.75f, 1.0f});
    vx_font_desc fd{};
    fd.struct_size = sizeof(fd);
    fd.size = 9.0f;
    vx_font *font = nullptr;
    vx_font_desc bold = fd;
    bold.size = 11.0f;
    bold.weight = VX_FONT_WEIGHT_SEMIBOLD;
    vx_font *title = nullptr;
    if (info->text != nullptr) {
        vx_font_create(info->text, &fd, &font);
        vx_font_create(info->text, &bold, &title);
    }
    const vx_color white{1.0f, 1.0f, 1.0f, 1.0f};
    const vx_color ink{0.10f, 0.14f, 0.25f, 1.0f};
    if (title != nullptr) {
        char head[160];
        std::snprintf(head, sizeof(head), "%s \xE2\x80\x94 %s", vx_tr(g.app, "Files"), kTitle);
        page_text(canvas, info, title, head, c.x + 6.0f, c.y + 12.0f, false, white);
        char number[64];
        std::snprintf(number, sizeof(number), "%u / %u", info->page + 1U, info->page_count);
        page_text(canvas, info, title, number, c.x + c.width - 6.0f, c.y + 12.0f, true, white);
    }
    const size_t first = static_cast<size_t>(info->page) * 40U;
    const size_t n = vx_model_visible_count(g.model);
    for (size_t i = first; i < std::min(n, first + 40U); ++i) {
        const float y = c.y + 32.0f + static_cast<float>(i - first) * 16.0f;
        const vx_rect band{c.x, y, c.width, 12.0f};
        vx_canvas_fill_rect(canvas, &band, vx_color{0.90f, 0.92f, 0.97f, 1.0f});
        if (font == nullptr) {
            continue;
        }
        const uint32_t row = vx_model_visible_at(g.model, i);
        char cells[3][96] = {};
        for (uint32_t col = 0; col < 3; ++col) {
            vx_model_get_cell(g.model, row, col, cells[col], sizeof(cells[col]));
        }
        const float mid = y + 6.0f;
        page_text(canvas, info, font, cells[0], c.x + 6.0f, mid, false, ink);
        page_text(canvas, info, font, cells[1], c.x + c.width * 0.45f, mid, false, ink);
        page_text(canvas, info, font, cells[2], c.x + c.width - 6.0f, mid, true, ink);
    }
    if (title != nullptr) {
        vx_font_destroy(title);
    }
    if (font != nullptr) {
        vx_font_destroy(font);
    }
    return true;
}

bool on_print(vx_ui_window *win, uint32_t, void *) {
    Gallery &g = *g_gallery;
    vx_ui_print_desc d{};
    d.struct_size = sizeof(d);
    d.title = kTitle;
    d.page_count = static_cast<uint32_t>(std::max<size_t>(1U, (vx_model_visible_count(g.model) + 39U) / 40U));
    d.page_count = std::min<uint32_t>(d.page_count, 20U);
    d.draw_page = draw_page;
    vx_ui_print_preview(win, &d, nullptr);
    return true;
}

void on_print_button(vx_widget *, uint32_t, void *) { on_print(g_gallery->win, 0, nullptr); }

void on_inspector(vx_widget *, uint32_t, void *) {
    if (vx_ui_inspector_close(g_gallery->app) != VX_OK) {
        vx_ui_inspector_open(g_gallery->win, nullptr);
    }
}

// ---- the window ------------------------------------------------------------------------------------

const char *const kFolders[] = {"src", "include", "docs", "tests", "examples", "assets", "tools", "bindings"};
const char *const kExtensions[] = {".cpp", ".h", ".md", ".py", ".png", ".json"};

void build(Gallery &g) {
    vx_widget *root = vx_ui_window_root(g.win);
    {
        vx_layout_style st{};
        st.struct_size = sizeof(st);
        vx_widget_get_style(root, &st);
        st.align_items = VX_ALIGN_STRETCH;
        st.row_gap = 0.0f;
        vx_widget_set_style(root, &st);
    }
    // Toolbar.
    g.toolbar = add(root, VX_WIDGET_TOOLBAR);
    vx_widget_set_accessible_label(g.toolbar, "Main");
    vx_widget_connect(add_key(g.toolbar, VX_WIDGET_BUTTON, "Animate"), VX_WIDGET_ON_ACTIVATE, on_animate, nullptr,
                      nullptr);
    vx_widget_connect(add_key(g.toolbar, VX_WIDGET_BUTTON, "Accent"), VX_WIDGET_ON_ACTIVATE, on_accent, nullptr,
                      nullptr);
    vx_widget_connect(add_key(g.toolbar, VX_WIDGET_TOGGLE, "Bigger text"), VX_WIDGET_ON_CHANGE, on_bigger, nullptr,
                      nullptr);
    add(g.toolbar, VX_WIDGET_SEPARATOR);
    vx_widget_connect(add_key(g.toolbar, VX_WIDGET_BUTTON, "Notify"), VX_WIDGET_ON_ACTIVATE, on_notify, nullptr,
                      nullptr);
    vx_widget_connect(add_key(g.toolbar, VX_WIDGET_BUTTON, "Print"), VX_WIDGET_ON_ACTIVATE, on_print_button, nullptr,
                      nullptr);
    vx_widget_connect(add_key(g.toolbar, VX_WIDGET_BUTTON, "Inspector"), VX_WIDGET_ON_ACTIVATE, on_inspector, nullptr,
                      nullptr);

    vx_widget *body = add(root, VX_WIDGET_ROW);
    grow(body, 1.0f);
    {
        vx_layout_style st{};
        st.struct_size = sizeof(st);
        vx_widget_get_style(body, &st);
        st.align_items = VX_ALIGN_STRETCH;
        st.column_gap = 12.0f;
        st.padding = vx_edges{12.0f, 12.0f, 12.0f, 12.0f};
        vx_widget_set_style(body, &st);
    }

    // Left: settings accordion.
    vx_widget *left = add(body, VX_WIDGET_COLUMN);
    vx_widget_set_size(left, 260.0f, 0.0f);
    g.accordion = add(left, VX_WIDGET_ACCORDION);
    vx_widget *lang = nullptr;
    vx_accordion_add_section(g.accordion, nullptr, &lang);
    vx_widget_set_text_key(lang, nullptr, "Language");
    g.language = add(lang, VX_WIDGET_DROPDOWN);
    vx_widget_set_accessible_label(g.language, "Language");
    for (const char *n : kLanguageNames) {
        vx_widget_add_item(g.language, n);
    }
    vx_widget_set_value(g.language, 0.0);
    vx_widget_connect(g.language, VX_WIDGET_ON_CHANGE, on_language, nullptr, nullptr);
    g.date_label = add(lang, VX_WIDGET_LABEL);
    g.money_label = add(lang, VX_WIDGET_LABEL);
    vx_widget *look = nullptr;
    vx_accordion_add_section(g.accordion, nullptr, &look);
    vx_widget_set_text_key(look, nullptr, "Appearance");
    add(look, VX_WIDGET_LABEL, "Follows the desktop's accent color unless you pick one.");
    vx_widget *about = nullptr;
    vx_accordion_add_section(g.accordion, nullptr, &about);
    vx_widget_set_text_key(about, nullptr, "About");
    g.link = add_key(about, VX_WIDGET_HYPERLINK, "Project website");
    vx_hyperlink_set_url(g.link, "https://github.com/rahmatullohismoilov/vexel-core");
    vx_widget_set_value(lang, 1.0);

    // Middle: a card (styled) with the shipping form.
    vx_widget *mid = add(body, VX_WIDGET_COLUMN);
    vx_widget_set_size(mid, 330.0f, 0.0f);
    vx_style *st = nullptr;
    if (vx_style_create(g.app, "accent-card", nullptr, &st) == VX_OK) {
        vx_style_set_number(st, "control.radius", 8.0f);
    }
    g.card = add_key(mid, VX_WIDGET_CARD, "Shipping");
    vx_widget_set_style_name(g.card, "accent-card");
    vx_widget_set_transition(g.card, VX_TRANSITION_SLIDE_UP, 220, VX_EASE_STANDARD);
    add_key(g.card, VX_WIDGET_LABEL, "Country");
    g.country = add(g.card, VX_WIDGET_COMBO_BOX);
    vx_widget_set_accessible_label(g.country, "Country");
    for (const char *c : {"Uzbekistan", "Ukraine", "United Kingdom", "United States", "Germany", "France",
                          "Kazakhstan", "Kyrgyzstan", "Tajikistan", "Turkey"}) {
        vx_widget_add_item(g.country, c);
    }
    add_key(g.card, VX_WIDGET_LABEL, "Delivery date");
    g.calendar = add(g.card, VX_WIDGET_CALENDAR);
    vx_widget_connect(g.calendar, VX_WIDGET_ON_CHANGE, on_calendar, nullptr, nullptr);
    g.details = add_key(g.card, VX_WIDGET_EXPANDER, "Details");
    vx_widget *opts = add(g.details, VX_WIDGET_GROUP_BOX);
    vx_widget_set_text_key(opts, nullptr, "Shipping");
    add_key(opts, VX_WIDGET_CHECKBOX, "Gift wrap");
    add_key(opts, VX_WIDGET_CHECKBOX, "Express");

    // Right: the filtered table on a model.
    vx_widget *right = add(body, VX_WIDGET_COLUMN);
    grow(right, 1.0f);
    vx_widget *head = add(right, VX_WIDGET_ROW);
    add_key(head, VX_WIDGET_LABEL, "Files");
    g.spinner = add(head, VX_WIDGET_SPINNER, "Indexing");
    vx_widget_set_value(g.spinner, 0.0); // idle: not busy, no animation clock
    g.search = add(right, VX_WIDGET_TEXT_INPUT);
    vx_widget_set_placeholder(g.search, vx_tr(g.app, "Filter files"));
    vx_widget_set_accessible_label(g.search, "Filter files");
    vx_signal_create_text(g.app, "", &g.query);
    vx_widget_bind(g.search, VX_WIDGET_PROP_TEXT, g.query);
    vx_model_create(g.app, 3, &g.model);
    vx_model_set_column_title(g.model, 0, "Name");
    vx_model_set_column_title(g.model, 1, "Folder");
    vx_model_set_column_title(g.model, 2, "Size");
    for (uint32_t i = 0; i < kRows; ++i) {
        char name[64];
        char size[32];
        std::snprintf(name, sizeof(name), "file_%04u%s", i, kExtensions[i % 6]);
        std::snprintf(size, sizeof(size), "%u", (i * 7919U) % 100000U);
        const char *cells[3] = {name, kFolders[i % 8], size};
        vx_model_insert_row(g.model, 0, SIZE_MAX, cells, 3, nullptr);
    }
    vx_model_set_filter(g.model, g.query, -1);
    g.table = add(right, VX_WIDGET_TABLE);
    grow(g.table, 1.0f);
    vx_widget_set_model(g.table, g.model);
    vx_signal_subscribe(vx_model_count_signal(g.model), on_count, nullptr, nullptr);

    // Status bar with fields.
    g.status = add(root, VX_WIDGET_STATUS_BAR);
    vx_widget_set_text_key(g.status, nullptr, "Ready");
    g.count = add(g.status, VX_WIDGET_LABEL);
    add(g.status, VX_WIDGET_SEPARATOR);
    add(g.status, VX_WIDGET_LABEL, "Phase 6");
    g.toast = add(root, VX_WIDGET_TOAST);

    vx_ui_window_add_shortcut(g.win, VX_KEY_P, VX_MOD_CTRL, on_print, nullptr, nullptr);
    vx_app_set_inspector_shortcut(g.app, true);
    refresh_formats(g);
}

// ---- measuring -----------------------------------------------------------------------------------

uint64_t frames_presented(Gallery &g) {
    vx_ui_frame_stats st{};
    st.struct_size = sizeof(st);
    vx_ui_window_get_frame_stats(g.win, &st);
    return st.frames;
}

void key(vx_ui_window *w, uint32_t keycode, uint32_t mods = 0) {
    vx_event e{};
    e.struct_size = sizeof(e);
    e.type = VX_EVENT_KEY;
    e.data.key.keycode = keycode;
    e.data.key.modifiers = mods;
    e.data.key.pressed = true;
    vx_ui_window_dispatch_event(w, &e);
    e.data.key.pressed = false;
    vx_ui_window_dispatch_event(w, &e);
    vx_ui_window_update(w);
}

void type(vx_ui_window *w, const char *text) {
    for (const char *c = text; *c != '\0'; ++c) {
        vx_event e{};
        e.struct_size = sizeof(e);
        e.type = VX_EVENT_TEXT_INPUT;
        e.data.text.utf8[0] = *c;
        vx_ui_window_dispatch_event(w, &e);
        vx_ui_window_update(w);
    }
}

// Everything, with the keyboard, the way a person would.
void exercise(Gallery &g) {
    vx_ui_window *w = g.win;
    vx_widget *first = vx_widget_child_at(g.toolbar, 0);
    vx_widget_focus(first);
    for (int i = 0; i < 2; ++i) { // Animate: out and back in
        key(w, VX_KEY_ENTER);
        vx_app_advance_animations(g.app, 500);
    }
    key(w, VX_KEY_RIGHT); // Accent, four times round the presets
    for (int i = 0; i < 4; ++i) {
        key(w, VX_KEY_ENTER);
    }
    key(w, VX_KEY_RIGHT); // Bigger text on and off
    key(w, VX_KEY_SPACE);
    key(w, VX_KEY_SPACE);
    key(w, VX_KEY_RIGHT); // Notify, then F6 to the toast and Escape
    key(w, VX_KEY_ENTER);
    vx_app_advance_animations(g.app, 500);
    key(w, VX_KEY_F6);
    key(w, VX_KEY_ESCAPE);
    vx_app_advance_animations(g.app, 500);
    // Languages: each one, then English again.
    for (int i = 4; i >= 0; --i) {
        vx_widget_set_value(g.language, static_cast<double>(i));
        vx_ui_window_update(w);
    }
    // Accordion sections with the arrows.
    vx_widget_focus(vx_widget_child_at(g.accordion, 0));
    for (int i = 0; i < 3; ++i) {
        key(w, VX_KEY_SPACE);
        key(w, VX_KEY_DOWN);
    }
    vx_app_advance_animations(g.app, 500);
    // Combo box: type, pick a suggestion.
    vx_widget_focus(g.country);
    type(w, "U");
    key(w, VX_KEY_DOWN);
    key(w, VX_KEY_DOWN);
    key(w, VX_KEY_ENTER);
    // Calendar: a few weeks and months, choose.
    vx_widget_focus(g.calendar);
    for (uint32_t k : {VX_KEY_RIGHT, VX_KEY_DOWN, VX_KEY_PAGE_DOWN, VX_KEY_PAGE_DOWN, VX_KEY_END, VX_KEY_HOME}) {
        key(w, k);
    }
    key(w, VX_KEY_ENTER);
    // Details expander.
    vx_widget_focus(g.details);
    key(w, VX_KEY_SPACE);
    vx_app_advance_animations(g.app, 500);
    key(w, VX_KEY_SPACE);
    vx_app_advance_animations(g.app, 500);
    // Filter the table, page it, clear the filter.
    vx_widget_focus(g.search);
    type(w, "_00");
    vx_widget_focus(g.table);
    for (int i = 0; i < 5; ++i) {
        key(w, VX_KEY_PAGE_DOWN);
    }
    key(w, VX_KEY_END, VX_MOD_CTRL);
    vx_signal_set_text(g.query, "");
    vx_model_sort(g.model, 2, true);
    vx_model_sort(g.model, -1, false);
    vx_ui_window_update(w);
    // The spinner while "indexing".
    vx_widget_set_value(g.spinner, 1.0);
    vx_ui_window_update(w);
    vx_app_advance_animations(g.app, 300);
    vx_widget_set_value(g.spinner, 0.0);
    // Print preview: page through, close.
    vx_ui_window *before[16] = {};
    const size_t n_before = std::min<size_t>(16U, vx_app_window_count(g.app));
    for (size_t i = 0; i < n_before; ++i) {
        before[i] = vx_app_window_at(g.app, i);
    }
    key(w, VX_KEY_P, VX_MOD_CTRL);
    for (size_t i = 0; i < vx_app_window_count(g.app); ++i) {
        vx_ui_window *pw = vx_app_window_at(g.app, i);
        if (std::find(before, before + n_before, pw) == before + n_before) {
            key(pw, VX_KEY_PAGE_DOWN);
            key(pw, VX_KEY_PAGE_DOWN);
            key(pw, VX_KEY_ESCAPE);
            break;
        }
    }
    // Inspector: open, select something, close.
    key(w, VX_KEY_I, VX_MOD_CTRL | VX_MOD_SHIFT);
    vx_ui_inspector_select(g.app, g.calendar);
    key(w, VX_KEY_I, VX_MOD_CTRL | VX_MOD_SHIFT);
    vx_app_advance_animations(g.app, 1000);
    vx_widget_focus(first);
    vx_ui_window_update(w);
}

double settle_seconds() {
    double release = 10.0;
    std::string env;
#if defined(_MSC_VER)
    char *value = nullptr;
    size_t length = 0;
    if (_dupenv_s(&value, &length, "VEXEL_GPU_IDLE_RELEASE_SECONDS") == 0 && value != nullptr) {
        env = value;
    }
    std::free(value);
#else
    if (const char *value = std::getenv("VEXEL_GPU_IDLE_RELEASE_SECONDS")) {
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

double wakeups_between(const vx_probe::WakeupSnapshot &a, const vx_probe::WakeupSnapshot &b) {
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
    vx_ui_frame_stats st{};
    st.struct_size = sizeof(st);
    vx_ui_window_get_frame_stats(g.win, &st);
    g.frames0 = st.frames;
    g.input0 = st.last_input_ns;
    g.cpu0 = vx_probe::process_cpu_seconds();
    g.wake0 = vx_probe::wakeup_snapshot(false);
    g.t0 = Clock::now();
}

// Input reached the window during the measurement (the real window on
// Windows sits under the person's cursor): it was not idle, so the numbers
// say nothing about the budget. Returns true when that happened.
bool input_during_measure(Gallery &g) {
    vx_ui_frame_stats st{};
    st.struct_size = sizeof(st);
    vx_ui_window_get_frame_stats(g.win, &st);
    return st.last_input_ns != g.input0;
}

bool end_measure(Gallery &g, double memory_budget_mb, const char *what) {
    const double secs = std::chrono::duration<double>(Clock::now() - g.t0).count();
    const double cpu = (vx_probe::process_cpu_seconds() - g.cpu0) / secs;
    const vx_probe::WakeupSnapshot wake1 = vx_probe::wakeup_snapshot(true);
    const double wakes = wakeups_between(g.wake0, wake1) - 1.0; // the timer that ends this measurement
    double shared = 0.0;
    const double mem = vx_probe::resident_mb(&shared);
    const double per_s = std::max(0.0, wakes) / secs;
    vx_app_stats s{};
    s.struct_size = sizeof(s);
    vx_app_get_stats(g.app, &s);
    // The timer ending this measurement is the only one allowed.
    const uint32_t timers = s.timers > 0U ? s.timers - 1U : 0U;
    std::printf("%s: %.1f s, CPU %.2f%%, wakeups %.2f/s, private memory %.1f MB (budget %.0f MB), "
                "shared %.1f MB, timers %u, animations %u, animation frames %llu\n",
                what, secs, cpu * 100.0, per_s, mem, memory_budget_mb, shared, timers, s.animations,
                static_cast<unsigned long long>(s.animation_frames));
    const bool ok = mem >= 0.0 && mem < memory_budget_mb && cpu <= kIdleCpuBudget && per_s <= kWakeupsPerSecond &&
                    timers == 0U && s.animations == 0U;
    if (!ok) {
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
        vx_ui_frame_stats st{};
        st.struct_size = sizeof(st);
        vx_ui_window_get_frame_stats(g.win, &st);
        std::printf("  during the measurement: %llu frame(s) presented, %s\n",
                    static_cast<unsigned long long>(st.frames - g.frames0),
                    st.last_input_ns != g.input0 ? "mouse or keyboard input on the window (it was not idle)"
                                                 : "no mouse or keyboard input");
    }
    std::printf("%s\n", ok ? "PASS" : "FAIL: over budget");
    return ok;
}

// VEXEL_STARTUP_TRACE=1: the framework lists its start-up steps on stderr
// at the first frame; --startup adds the moment the process exits.
bool startup_trace_on() {
    std::string env;
#if defined(_MSC_VER)
    char *value = nullptr;
    size_t length = 0;
    if (_dupenv_s(&value, &length, "VEXEL_STARTUP_TRACE") == 0 && value != nullptr) {
        env = value;
    }
    std::free(value);
#else
    if (const char *value = std::getenv("VEXEL_STARTUP_TRACE")) {
        env = value;
    }
#endif
    return !env.empty() && env != "0";
}

void poll(vx_app *app, void *) {
    Gallery &g = *g_gallery;
    const uint64_t frames = frames_presented(g);
    if (frames == 0) {
        return;
    }
    if (g.opt.startup) {
        if (startup_trace_on()) {
            std::fprintf(stderr, "  %8.1f           exit (--startup)\n", vx_process_uptime_ms());
            std::fflush(stderr);
        }
        std::fflush(stdout);
        std::_Exit(0); // the benchmark times process start to here
    }
    if (g.opt.frames >= 0) {
        if (frames >= static_cast<uint64_t>(g.opt.frames)) {
            vx_app_quit(app, 0);
        } else {
            key(g.win, VX_KEY_TAB); // nothing animates: move focus to present the next frame
        }
    }
}

void measure_step(vx_app *app, void *) {
    Gallery &g = *g_gallery;
    const bool load = g.opt.measure_load > 0.0;
    if (g.phase == 0) {
        if (load) {
            exercise(g);
        }
        g.phase = 1;
        vx_app_add_timer(app, static_cast<uint32_t>(settle_seconds() * 1000.0), 0, measure_step, nullptr, nullptr);
        return;
    }
    if (g.phase == 1) {
        g.phase = 2;
        begin_measure(g);
        const double secs = load ? g.opt.measure_load : g.opt.measure_idle;
        vx_app_add_timer(app, static_cast<uint32_t>(secs * 1000.0), 0, measure_step, nullptr, nullptr);
        return;
    }
    if (input_during_measure(g) && ++g.attempts < 3) {
        // Not idle: someone used the mouse or keyboard on the window. Settle
        // and measure again (at most 3 times).
        std::printf("%s: mouse or keyboard input reached the window during the measurement; measuring again\n",
                    load ? "load" : "idle");
        g.phase = 1;
        vx_app_add_timer(app, static_cast<uint32_t>(settle_seconds() * 1000.0), 0, measure_step, nullptr, nullptr);
        return;
    }
    const bool ok = load ? end_measure(g, kLoadMemoryBudgetMb, "load") : end_measure(g, kIdleMemoryBudgetMb, "idle");
    vx_app_quit(app, ok ? 0 : 3);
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
            o.chrome = c == "macos"   ? VX_CHROME_MACOS
                       : c == "win11" ? VX_CHROME_WIN11
                       : c == "linux" ? VX_CHROME_LINUX
                                      : VX_CHROME_NATIVE;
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
    vx_app_desc ad{};
    ad.struct_size = sizeof(ad);
    ad.name = kTitle;
#if defined(_WIN32)
    ad.chrome = VX_CHROME_WIN11;
#elif defined(__APPLE__)
    ad.chrome = VX_CHROME_MACOS;
#else
    ad.chrome = VX_CHROME_LINUX;
#endif
    if (vx_app_create(&ad, &g.app) != VX_OK) {
        std::fprintf(stderr, "app_features_gallery: vx_app_create failed\n");
        return 1;
    }
    load_translations(g.app);
    vx_app_set_locale(g.app, "en");
    vx_ui_window_desc wd{};
    wd.struct_size = sizeof(wd);
    wd.title = kTitle;
    wd.width = 1100;
    wd.height = 760;
    wd.flags = VX_WINDOW_RESIZABLE;
    wd.chrome = g.opt.chrome;
    if (vx_ui_window_create(g.app, &wd, &g.win) != VX_OK) {
        std::fprintf(stderr, "app_features_gallery: cannot create the window\n");
        vx_app_destroy(g.app);
        return 1;
    }
    build(g);
    if (g.opt.frames >= 0 || g.opt.startup) {
        vx_app_add_timer(g.app, 1, 1, poll, nullptr, nullptr);
    }
    if (g.opt.measure_idle > 0.0 || g.opt.measure_load > 0.0) {
        vx_app_add_timer(g.app, 300, 0, measure_step, nullptr, nullptr);
    }
    const int32_t code = vx_app_run(g.app);
    vx_app_destroy(g.app);
    return code;
}
