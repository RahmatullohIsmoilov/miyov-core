// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// vexel-ui (Layer 2), Phase 6: model/view data binding.
//
// A vx_model is a table of text rows, optionally nested (a tree). Views
// bound to it (LIST_VIEW, TABLE, TREE_VIEW, DROPDOWN, COMBO_BOX) are fed
// through their existing public sources: lists and tables read cells on
// demand (only the rows on screen), trees and item widgets are rebuilt when
// the model changes. Filters follow a text signal; the count of rows that
// pass is itself a number signal, so labels and computed signals stay in
// step with no glue code.
//
// Changes are coalesced per call: every mutation updates the visible list
// once, then notifies views and subscribers. Nothing here runs while idle.

#include <ui_internal.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>

namespace vexel::ui {

struct ModelBinding {
    vx_widget *widget = nullptr;
    vx_model *model = nullptr;
    vx_signal *row_signal = nullptr;
    uint32_t row_subscription = 0;
    uint32_t selected = 0; // model row id
    // TREE_VIEW: tree node id <-> model row id, and which rows are open.
    std::unordered_map<uint32_t, uint32_t> node_row;
    std::unordered_map<uint32_t, uint32_t> row_node;
    std::unordered_set<uint32_t> expanded;
    bool syncing = false;
};

void ModelBindingDeleter::operator()(ModelBinding *b) const { delete b; }

namespace {

std::string fold(const std::string &s) {
    std::string out = s;
    for (char &c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

bool parse_number(const std::string &s, double &out) {
    if (s.empty()) {
        return false;
    }
    char *end = nullptr;
    out = std::strtod(s.c_str(), &end);
    return end != nullptr && *end == '\0' && std::isfinite(out);
}

const std::string &cell(const vx_model::Row &r, uint32_t column) {
    static const std::string empty;
    return column < r.cells.size() ? r.cells[column] : empty;
}

std::vector<uint32_t> &children_of(vx_model &m, uint32_t parent) {
    return parent == 0 ? m.top : m.rows.at(parent).children;
}

bool row_matches(const vx_model &m, const vx_model::Row &r) {
    if (m.filter_text.empty()) {
        return true;
    }
    if (m.filter_column >= 0) {
        return fold(cell(r, static_cast<uint32_t>(m.filter_column))).find(m.filter_text) != std::string::npos;
    }
    return std::any_of(r.cells.begin(), r.cells.end(),
                       [&m](const std::string &c) { return fold(c).find(m.filter_text) != std::string::npos; });
}

// Order of `ids` under the model's sort.
void sort_ids(const vx_model &m, std::vector<uint32_t> &ids) {
    if (m.sort_column < 0) {
        std::stable_sort(ids.begin(), ids.end(),
                         [&m](uint32_t a, uint32_t b) { return m.rows.at(a).seq < m.rows.at(b).seq; });
        return;
    }
    const auto col = static_cast<uint32_t>(m.sort_column);
    const bool desc = m.sort_descending;
    std::stable_sort(ids.begin(), ids.end(), [&m, col, desc](uint32_t a, uint32_t b) {
        const std::string &x = cell(m.rows.at(a), col);
        const std::string &y = cell(m.rows.at(b), col);
        double nx = 0.0;
        double ny = 0.0;
        int c = 0;
        const bool xn = parse_number(x, nx);
        const bool yn = parse_number(y, ny);
        if (xn && yn) {
            c = nx < ny ? -1 : (nx > ny ? 1 : 0);
        } else if (xn != yn) {
            c = xn ? -1 : 1; // numbers before text
        } else {
            const std::string fx = fold(x);
            const std::string fy = fold(y);
            c = fx.compare(fy);
        }
        return desc ? c > 0 : c < 0;
    });
}

// Tree: whether a row passes or has a passing descendant.
bool compute_shown(vx_model &m, uint32_t id) {
    vx_model::Row &r = m.rows.at(id);
    bool any = row_matches(m, r);
    for (const uint32_t c : r.children) {
        any = compute_shown(m, c) || any;
    }
    m.shown[id] = any;
    return any;
}

void recompute(vx_model &m) {
    if (m.sort_column >= 0) {
        sort_ids(m, m.top); // new and edited rows take their sorted place
    }
    m.shown.clear();
    m.visible.clear();
    for (const uint32_t id : m.top) {
        if (compute_shown(m, id) && row_matches(m, m.rows.at(id))) {
            m.visible.push_back(id);
        }
    }
    if (m.count_signal != nullptr) {
        vx_signal_set_number(m.count_signal, static_cast<double>(m.visible.size()));
    }
}

// ---- views ----------------------------------------------------------------------

size_t list_text(size_t index, char *buffer, size_t size, void *userdata) {
    auto *b = static_cast<ModelBinding *>(userdata);
    const vx_model &m = *b->model;
    if (index >= m.visible.size()) {
        return copy_out(std::string(), buffer, size);
    }
    return copy_out(cell(m.rows.at(m.visible[index]), m.display_column), buffer, size);
}

size_t table_text(size_t row, size_t column, char *buffer, size_t size, void *userdata) {
    auto *b = static_cast<ModelBinding *>(userdata);
    const vx_model &m = *b->model;
    if (row >= m.visible.size() || column > 0xFFFFFFFFU) {
        return copy_out(std::string(), buffer, size);
    }
    return copy_out(cell(m.rows.at(m.visible[row]), static_cast<uint32_t>(column)), buffer, size);
}

long visible_index(const vx_model &m, uint32_t row) {
    const auto it = std::find(m.visible.begin(), m.visible.end(), row);
    return it == m.visible.end() ? -1 : static_cast<long>(it - m.visible.begin());
}

void add_tree_nodes(ModelBinding &b, uint32_t row, uint32_t parent_node) {
    vx_model &m = *b.model;
    const auto shown = m.shown.find(row);
    if (shown == m.shown.end() || !shown->second) {
        return;
    }
    const vx_model::Row &r = m.rows.at(row);
    uint32_t node = 0;
    if (vx_tree_view_add_node(b.widget, parent_node, cell(r, m.display_column).c_str(), &node) != VX_OK) {
        return;
    }
    b.node_row[node] = row;
    b.row_node[row] = node;
    std::vector<uint32_t> kids = r.children;
    sort_ids(m, kids);
    for (const uint32_t c : kids) {
        add_tree_nodes(b, c, node);
    }
}

void write_row_signal(ModelBinding &b) {
    if (b.row_signal != nullptr) {
        b.syncing = true;
        vx_signal_set_number(b.row_signal, static_cast<double>(b.selected));
        b.syncing = false;
    }
}

// Show the binding's selected row in the widget (no ON_CHANGE).
void push_selection(ModelBinding &b) {
    vx_widget *w = b.widget;
    vx_model &m = *b.model;
    b.syncing = true;
    switch (w->kind) {
    case VX_WIDGET_TREE_VIEW: {
        const auto it = b.row_node.find(b.selected);
        w->set_value(it == b.row_node.end() ? 0.0 : static_cast<double>(it->second), false);
        break;
    }
    case VX_WIDGET_COMBO_BOX:
        if (b.selected != 0 && m.rows.count(b.selected) != 0U) {
            vx_widget_set_text(w, cell(m.rows.at(b.selected), m.display_column).c_str());
        }
        break;
    default:
        w->set_value(static_cast<double>(visible_index(m, b.selected)), false);
        break;
    }
    b.syncing = false;
}

// Rebuild what the widget shows from the model.
void refresh_view(ModelBinding &b) {
    vx_widget *w = b.widget;
    vx_model &m = *b.model;
    if (b.selected != 0 && (m.rows.count(b.selected) == 0U)) {
        b.selected = 0;
    }
    b.syncing = true;
    switch (w->kind) {
    case VX_WIDGET_LIST_VIEW:
        vx_list_view_set_source(w, m.visible.size(), list_text, &b);
        break;
    case VX_WIDGET_TABLE:
        vx_table_set_source(w, m.visible.size(), table_text, &b);
        break;
    case VX_WIDGET_TREE_VIEW: {
        // Keep which rows are open across the rebuild.
        for (const auto &[node, row] : b.node_row) {
            if (vx_tree_view_is_expanded(w, node)) {
                b.expanded.insert(row);
            } else {
                b.expanded.erase(row);
            }
        }
        vx_tree_view_clear(w);
        b.node_row.clear();
        b.row_node.clear();
        std::vector<uint32_t> tops = m.top;
        sort_ids(m, tops);
        for (const uint32_t r : tops) {
            add_tree_nodes(b, r, 0);
        }
        for (auto it = b.expanded.begin(); it != b.expanded.end();) {
            const auto n = b.row_node.find(*it);
            if (m.rows.count(*it) == 0U) {
                it = b.expanded.erase(it);
                continue;
            }
            if (n != b.row_node.end()) {
                vx_tree_view_set_expanded(w, n->second, true);
            }
            ++it;
        }
        if (!m.filter_text.empty()) {
            // Filtering opens the ancestors of matches.
            for (const auto &[node, row] : b.node_row) {
                if (!m.rows.at(row).children.empty()) {
                    vx_tree_view_set_expanded(w, node, true);
                }
            }
        }
        break;
    }
    case VX_WIDGET_DROPDOWN:
    case VX_WIDGET_COMBO_BOX: {
        std::string text;
        if (w->kind == VX_WIDGET_COMBO_BOX) {
            text = w->text;
        }
        vx_widget_clear_items(w);
        for (const uint32_t r : m.visible) {
            vx_widget_add_item(w, cell(m.rows.at(r), m.display_column).c_str());
        }
        if (w->kind == VX_WIDGET_COMBO_BOX && w->text != text) {
            vx_widget_set_text(w, text.c_str());
        }
        break;
    }
    default:
        break;
    }
    b.syncing = false;
    push_selection(b);
}

void notify(vx_model &m, uint32_t change, uint32_t row) {
    ++m.notifying;
    const std::vector<vx_widget *> views = m.views;
    for (vx_widget *w : views) {
        if (std::find(m.views.begin(), m.views.end(), w) == m.views.end() || !w->model_binding) {
            continue;
        }
        ModelBinding &b = *w->model_binding;
        const uint32_t before = b.selected;
        // Lists and tables read cells on demand, but cache the rows on screen
        // (text and accessibility names): refresh_view drops that cache.
        if (change == VX_MODEL_CELLS_CHANGED && w->kind == VX_WIDGET_TREE_VIEW &&
                   b.row_node.count(row) != 0U && m.filter_text.empty() && m.sort_column < 0) {
            b.syncing = true;
            vx_tree_view_set_node_text(w, b.row_node.at(row), cell(m.rows.at(row), m.display_column).c_str());
            b.syncing = false;
        } else {
            refresh_view(b);
        }
        if (b.selected != before) {
            write_row_signal(b);
            w->emit(VX_WIDGET_ON_SELECT);
        }
    }
    const std::vector<vx_model::Subscriber> subs = m.subscribers;
    for (const auto &s : subs) {
        const bool alive = std::any_of(m.subscribers.begin(), m.subscribers.end(),
                                       [&s](const vx_model::Subscriber &x) { return x.id == s.id; });
        if (alive && s.fn != nullptr) {
            s.fn(&m, change, row, s.userdata);
        }
    }
    --m.notifying;
}

void changed(vx_model &m, uint32_t change, uint32_t row) {
    recompute(m);
    notify(m, change, row);
}

void filter_changed(vx_signal *s, void *userdata) {
    auto *m = static_cast<vx_model *>(userdata);
    std::string text = s->kind == VX_SIGNAL_TEXT ? s->text : std::string();
    text = fold(text);
    if (text == m->filter_text) {
        return;
    }
    m->filter_text = std::move(text);
    changed(*m, VX_MODEL_RESET, 0);
}

void row_signal_changed(vx_signal *s, void *userdata) {
    auto *b = static_cast<ModelBinding *>(userdata);
    if (b->syncing) {
        return;
    }
    const double v = vx_signal_get_number(s);
    const uint32_t row = v >= 1.0 && v <= 4294967295.0 ? static_cast<uint32_t>(v) : 0U;
    if (row == b->selected || (row != 0 && b->model->rows.count(row) == 0U)) {
        return;
    }
    b->selected = row;
    push_selection(*b);
    b->widget->emit(VX_WIDGET_ON_SELECT);
}

void unbind_view(vx_widget *w) {
    if (!w->model_binding) {
        return;
    }
    ModelBinding &b = *w->model_binding;
    if (b.row_signal != nullptr) {
        vx_signal_unsubscribe(b.row_signal, b.row_subscription);
    }
    vx_model *m = b.model;
    if (m != nullptr) {
        m->views.erase(std::remove(m->views.begin(), m->views.end(), w), m->views.end());
    }
    w->model_binding.reset();
}

void erase_subtree(vx_model &m, uint32_t id) {
    std::vector<uint32_t> stack{id};
    while (!stack.empty()) {
        const uint32_t r = stack.back();
        stack.pop_back();
        auto it = m.rows.find(r);
        if (it == m.rows.end()) {
            continue;
        }
        stack.insert(stack.end(), it->second.children.begin(), it->second.children.end());
        m.rows.erase(it);
    }
}

} // namespace

// A view emitted ON_CHANGE (the user moved its selection).
void model_view_changed(vx_widget *w) {
    if (!w->model_binding || w->model_binding->syncing) {
        return;
    }
    ModelBinding &b = *w->model_binding;
    const vx_model &m = *b.model;
    uint32_t row = 0;
    if (w->kind == VX_WIDGET_TREE_VIEW) {
        const auto v = w->get_value();
        const auto it = b.node_row.find(v >= 1.0 ? static_cast<uint32_t>(v) : 0U);
        row = it == b.node_row.end() ? 0U : it->second;
    } else {
        const double v = w->get_value();
        if (v >= 0.0 && v < static_cast<double>(m.visible.size())) {
            row = m.visible[static_cast<size_t>(v)];
        }
    }
    if (row == b.selected) {
        return;
    }
    b.selected = row;
    write_row_signal(b);
    w->emit(VX_WIDGET_ON_SELECT);
}

void model_widget_gone(App &app, vx_widget *w) {
    (void)app;
    unbind_view(w);
}

void model_signal_gone(App &app, vx_signal *s) {
    for (auto &m : app.models) {
        if (m->filter == s) {
            m->filter = nullptr;
            m->filter_subscription = 0;
        }
        for (vx_widget *w : m->views) {
            if (w->model_binding && w->model_binding->row_signal == s) {
                w->model_binding->row_signal = nullptr;
                w->model_binding->row_subscription = 0;
            }
        }
        if (m->count_signal == s) {
            m->count_signal = nullptr;
        }
    }
}

void model_destroy_all(App &app) {
    while (!app.models.empty()) {
        vx_model_destroy(app.models.back().get());
    }
}

} // namespace vexel::ui

using vexel::ui::App;

extern "C" {

vx_result vx_model_create(vx_app *app, uint32_t column_count, vx_model **out_model) {
    if (out_model != nullptr) {
        *out_model = nullptr;
    }
    if (app == nullptr || out_model == nullptr || column_count == 0 || column_count > 1024) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    try {
        auto m = std::make_unique<vx_model>();
        m->app = app;
        m->columns = column_count;
        m->titles.resize(column_count);
        *out_model = m.get();
        app->models.push_back(std::move(m));
    } catch (const std::bad_alloc &) {
        return VX_ERROR_OUT_OF_MEMORY;
    }
    return VX_OK;
}

void vx_model_destroy(vx_model *model) {
    if (model == nullptr) {
        return;
    }
    App &app = *model->app;
    while (!model->views.empty()) {
        vx_widget *view = model->views.back();
        vexel::ui::unbind_view(view);
        // Lists and tables read rows through the binding: they empty.
        // Trees, dropdowns and combo boxes keep their own copies.
        if (view->kind == VX_WIDGET_LIST_VIEW) {
            vx_list_view_set_source(view, 0, nullptr, nullptr);
        } else if (view->kind == VX_WIDGET_TABLE) {
            vx_table_set_source(view, 0, nullptr, nullptr);
        }
    }
    if (model->filter != nullptr) {
        vx_signal_unsubscribe(model->filter, model->filter_subscription);
        model->filter = nullptr;
    }
    if (model->count_signal != nullptr) {
        vx_signal *s = model->count_signal;
        model->count_signal = nullptr;
        vx_signal_destroy(s);
    }
    auto it = std::find_if(app.models.begin(), app.models.end(),
                           [model](const std::unique_ptr<vx_model> &p) { return p.get() == model; });
    if (it != app.models.end()) {
        app.models.erase(it);
    }
}

uint32_t vx_model_column_count(const vx_model *model) { return model != nullptr ? model->columns : 0U; }

vx_result vx_model_set_column_title(vx_model *model, uint32_t column, const char *title_utf8) {
    if (model == nullptr || column >= model->columns) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    model->titles[column] = title_utf8 != nullptr ? title_utf8 : "";
    return VX_OK;
}

vx_result vx_model_set_display_column(vx_model *model, uint32_t column) {
    if (model == nullptr || column >= model->columns) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (model->display_column != column) {
        model->display_column = column;
        vexel::ui::changed(*model, VX_MODEL_RESET, 0);
    }
    return VX_OK;
}

vx_result vx_model_insert_row(vx_model *model, uint32_t parent_id, size_t index, const char *const *cells_utf8,
                              uint32_t cell_count, uint32_t *out_row_id) {
    if (out_row_id != nullptr) {
        *out_row_id = 0;
    }
    if (model == nullptr || (cell_count > 0 && cells_utf8 == nullptr) || cell_count > model->columns ||
        (parent_id != 0 && model->rows.count(parent_id) == 0U)) {
        return model == nullptr || parent_id == 0 || model->rows.count(parent_id) != 0U ? VX_ERROR_INVALID_ARGUMENT
                                                                                       : VX_ERROR_NOT_FOUND;
    }
    if (model->next_id == 0) {
        return VX_ERROR_OUT_OF_MEMORY; // ids exhausted
    }
    try {
        vx_model::Row r;
        r.id = model->next_id;
        r.parent = parent_id;
        r.seq = model->next_seq;
        r.cells.resize(model->columns);
        for (uint32_t i = 0; i < cell_count; ++i) {
            r.cells[i] = cells_utf8[i] != nullptr ? cells_utf8[i] : "";
        }
        std::vector<uint32_t> &siblings = vexel::ui::children_of(*model, parent_id);
        const size_t at = std::min(index, siblings.size());
        // Insertion order follows the position given, so an unsorted view
        // shows rows where they were inserted.
        if (at < siblings.size()) {
            const uint64_t next = model->rows.at(siblings[at]).seq;
            // Renumber the siblings from `at` on (rare: inserting mid-list).
            uint64_t s = next;
            r.seq = s;
            for (size_t i = at; i < siblings.size(); ++i) {
                model->rows.at(siblings[i]).seq = ++s;
            }
            model->next_seq = std::max(model->next_seq, s + 1);
        } else {
            ++model->next_seq;
        }
        model->rows.emplace(r.id, std::move(r));
        siblings.insert(siblings.begin() + static_cast<std::ptrdiff_t>(at), model->next_id);
    } catch (const std::bad_alloc &) {
        model->rows.erase(model->next_id);
        return VX_ERROR_OUT_OF_MEMORY;
    }
    const uint32_t id = model->next_id++;
    if (out_row_id != nullptr) {
        *out_row_id = id;
    }
    std::vector<uint32_t> &top = model->top;
    if (parent_id == 0 && model->sort_column < 0 && !top.empty() && top.back() == id) {
        // Appending a top-level row to an unsorted model (filling a model
        // row by row): only this row's place is new, so update the visible
        // rows instead of recomputing them all (O(n) per row, O(n^2) for
        // the whole fill: 0.5 s for 5,000 rows).
        const bool matches = vexel::ui::row_matches(*model, model->rows.at(id));
        try {
            model->shown[id] = matches;
            if (matches) {
                model->visible.push_back(id);
            }
        } catch (const std::bad_alloc &) {
            vexel::ui::changed(*model, VX_MODEL_ROWS_INSERTED, id);
            return VX_OK;
        }
        if (model->count_signal != nullptr) {
            vx_signal_set_number(model->count_signal, static_cast<double>(model->visible.size()));
        }
        vexel::ui::notify(*model, VX_MODEL_ROWS_INSERTED, id);
        return VX_OK;
    }
    vexel::ui::changed(*model, VX_MODEL_ROWS_INSERTED, id);
    return VX_OK;
}

vx_result vx_model_remove_row(vx_model *model, uint32_t row_id) {
    if (model == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    auto it = model->rows.find(row_id);
    if (it == model->rows.end()) {
        return VX_ERROR_NOT_FOUND;
    }
    std::vector<uint32_t> &siblings = vexel::ui::children_of(*model, it->second.parent);
    siblings.erase(std::remove(siblings.begin(), siblings.end(), row_id), siblings.end());
    vexel::ui::erase_subtree(*model, row_id);
    vexel::ui::changed(*model, VX_MODEL_ROWS_REMOVED, row_id);
    return VX_OK;
}

vx_result vx_model_clear(vx_model *model) {
    if (model == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    model->rows.clear();
    model->top.clear();
    vexel::ui::changed(*model, VX_MODEL_RESET, 0);
    return VX_OK;
}

vx_result vx_model_set_cell(vx_model *model, uint32_t row_id, uint32_t column, const char *text_utf8) {
    if (model == nullptr || column >= model->columns) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    auto it = model->rows.find(row_id);
    if (it == model->rows.end()) {
        return VX_ERROR_NOT_FOUND;
    }
    const std::string text = text_utf8 != nullptr ? text_utf8 : "";
    if (it->second.cells[column] == text) {
        return VX_OK;
    }
    try {
        it->second.cells[column] = text;
    } catch (const std::bad_alloc &) {
        return VX_ERROR_OUT_OF_MEMORY;
    }
    // Filter or sort may move the row: a full refresh; otherwise only the cell.
    const bool moves = !model->filter_text.empty() || model->sort_column == static_cast<int32_t>(column);
    vexel::ui::changed(*model, moves ? VX_MODEL_RESET : VX_MODEL_CELLS_CHANGED, moves ? 0 : row_id);
    return VX_OK;
}

size_t vx_model_get_cell(const vx_model *model, uint32_t row_id, uint32_t column, char *buffer,
                         size_t buffer_size) {
    if (model == nullptr || column >= model->columns) {
        return vexel::ui::copy_out(std::string(), buffer, buffer_size);
    }
    const auto it = model->rows.find(row_id);
    if (it == model->rows.end()) {
        return vexel::ui::copy_out(std::string(), buffer, buffer_size);
    }
    return vexel::ui::copy_out(it->second.cells[column], buffer, buffer_size);
}

size_t vx_model_child_count(const vx_model *model, uint32_t parent_id) {
    if (model == nullptr) {
        return 0;
    }
    if (parent_id == 0) {
        return model->top.size();
    }
    const auto it = model->rows.find(parent_id);
    return it == model->rows.end() ? 0 : it->second.children.size();
}

uint32_t vx_model_child_at(const vx_model *model, uint32_t parent_id, size_t index) {
    if (model == nullptr) {
        return 0;
    }
    const std::vector<uint32_t> *list = &model->top;
    if (parent_id != 0) {
        const auto it = model->rows.find(parent_id);
        if (it == model->rows.end()) {
            return 0;
        }
        list = &it->second.children;
    }
    return index < list->size() ? (*list)[index] : 0U;
}

uint32_t vx_model_parent(const vx_model *model, uint32_t row_id) {
    if (model == nullptr) {
        return 0;
    }
    const auto it = model->rows.find(row_id);
    return it == model->rows.end() ? 0U : it->second.parent;
}

bool vx_model_contains(const vx_model *model, uint32_t row_id) {
    return model != nullptr && model->rows.count(row_id) != 0U;
}

vx_result vx_model_sort(vx_model *model, int32_t column, bool descending) {
    if (model == nullptr || column >= static_cast<int32_t>(model->columns)) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    model->sort_column = column < 0 ? -1 : column;
    model->sort_descending = descending;
    // Lists and tables show `visible` in order: sort the top level; trees
    // sort each level as they are built.
    vexel::ui::sort_ids(*model, model->top);
    vexel::ui::changed(*model, VX_MODEL_RESET, 0);
    return VX_OK;
}

vx_result vx_model_set_filter(vx_model *model, vx_signal *text_signal, int32_t column) {
    if (model == nullptr || column >= static_cast<int32_t>(model->columns) ||
        (text_signal != nullptr && (text_signal->app != model->app || text_signal->kind != VX_SIGNAL_TEXT))) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    if (model->filter != nullptr) {
        vx_signal_unsubscribe(model->filter, model->filter_subscription);
        model->filter = nullptr;
        model->filter_subscription = 0;
    }
    model->filter_column = column < 0 ? -1 : column;
    if (text_signal != nullptr) {
        const vx_result r = vx_signal_subscribe(text_signal, vexel::ui::filter_changed, model,
                                                &model->filter_subscription);
        if (r != VX_OK) {
            return r;
        }
        model->filter = text_signal;
    }
    model->filter_text = text_signal != nullptr ? vexel::ui::fold(text_signal->text) : std::string();
    vexel::ui::changed(*model, VX_MODEL_RESET, 0);
    return VX_OK;
}

size_t vx_model_visible_count(const vx_model *model) { return model != nullptr ? model->visible.size() : 0; }

uint32_t vx_model_visible_at(const vx_model *model, size_t index) {
    return model != nullptr && index < model->visible.size() ? model->visible[index] : 0U;
}

vx_signal *vx_model_count_signal(vx_model *model) {
    if (model == nullptr) {
        return nullptr;
    }
    if (model->count_signal == nullptr) {
        vx_signal_create_number(static_cast<vx_app *>(model->app), static_cast<double>(model->visible.size()), &model->count_signal);
    }
    return model->count_signal;
}

vx_result vx_model_subscribe(vx_model *model, vx_model_fn callback, void *userdata, uint32_t *out_subscription_id) {
    if (out_subscription_id != nullptr) {
        *out_subscription_id = 0;
    }
    if (model == nullptr || callback == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    try {
        const uint32_t id = model->next_subscription++;
        model->subscribers.push_back(vx_model::Subscriber{id, callback, userdata});
        if (out_subscription_id != nullptr) {
            *out_subscription_id = id;
        }
    } catch (const std::bad_alloc &) {
        return VX_ERROR_OUT_OF_MEMORY;
    }
    return VX_OK;
}

vx_result vx_model_unsubscribe(vx_model *model, uint32_t subscription_id) {
    if (model == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    auto &s = model->subscribers;
    const auto it = std::find_if(s.begin(), s.end(),
                                 [subscription_id](const vx_model::Subscriber &x) { return x.id == subscription_id; });
    if (it == s.end()) {
        return VX_ERROR_NOT_FOUND;
    }
    s.erase(it);
    return VX_OK;
}

vx_result vx_widget_set_model(vx_widget *widget, vx_model *model) {
    if (widget == nullptr || (model != nullptr && model->app != &widget->window->app)) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    switch (widget->kind) {
    case VX_WIDGET_LIST_VIEW:
    case VX_WIDGET_TABLE:
    case VX_WIDGET_TREE_VIEW:
    case VX_WIDGET_DROPDOWN:
    case VX_WIDGET_COMBO_BOX:
        break;
    default:
        return VX_ERROR_UNSUPPORTED;
    }
    if (widget->model_binding && widget->model_binding->model == model) {
        return VX_OK;
    }
    vx_signal *row_signal = widget->model_binding ? widget->model_binding->row_signal : nullptr;
    vexel::ui::unbind_view(widget);
    // The old source read through the binding just freed.
    if (widget->kind == VX_WIDGET_LIST_VIEW) {
        vx_list_view_set_source(widget, 0, nullptr, nullptr);
    } else if (widget->kind == VX_WIDGET_TABLE) {
        vx_table_set_source(widget, 0, nullptr, nullptr);
    }
    if (model == nullptr) {
        return VX_OK;
    }
    try {
        widget->model_binding.reset(new vexel::ui::ModelBinding());
        model->views.push_back(widget);
    } catch (const std::bad_alloc &) {
        widget->model_binding.reset();
        return VX_ERROR_OUT_OF_MEMORY;
    }
    vexel::ui::ModelBinding &b = *widget->model_binding;
    b.widget = widget;
    b.model = model;
    if (widget->kind == VX_WIDGET_TABLE && vx_table_column_count(widget) == 0) {
        for (uint32_t c = 0; c < model->columns; ++c) {
            vx_table_add_column(widget, model->titles[c].c_str(), 0.0f);
        }
    }
    vexel::ui::refresh_view(b);
    if (row_signal != nullptr) {
        vx_widget_bind_model_row(widget, row_signal);
    }
    return VX_OK;
}

vx_model *vx_widget_get_model(const vx_widget *widget) {
    return widget != nullptr && widget->model_binding ? widget->model_binding->model : nullptr;
}

uint32_t vx_widget_get_model_row(const vx_widget *widget) {
    return widget != nullptr && widget->model_binding ? widget->model_binding->selected : 0U;
}

vx_result vx_widget_select_model_row(vx_widget *widget, uint32_t row_id) {
    if (widget == nullptr || !widget->model_binding) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    vexel::ui::ModelBinding &b = *widget->model_binding;
    if (row_id != 0 && b.model->rows.count(row_id) == 0U) {
        return VX_ERROR_NOT_FOUND;
    }
    if (b.selected == row_id) {
        return VX_OK;
    }
    b.selected = row_id;
    vexel::ui::push_selection(b);
    vexel::ui::write_row_signal(b);
    widget->emit(VX_WIDGET_ON_SELECT);
    return VX_OK;
}

vx_result vx_widget_bind_model_row(vx_widget *widget, vx_signal *signal) {
    if (widget == nullptr || !widget->model_binding ||
        (signal != nullptr && (signal->kind != VX_SIGNAL_NUMBER || signal->app != &widget->window->app))) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    vexel::ui::ModelBinding &b = *widget->model_binding;
    if (b.row_signal != nullptr) {
        vx_signal_unsubscribe(b.row_signal, b.row_subscription);
        b.row_signal = nullptr;
        b.row_subscription = 0;
    }
    if (signal == nullptr) {
        return VX_OK;
    }
    const vx_result r = vx_signal_subscribe(signal, vexel::ui::row_signal_changed, &b, &b.row_subscription);
    if (r != VX_OK) {
        return r;
    }
    b.row_signal = signal;
    vexel::ui::row_signal_changed(signal, &b); // the signal leads
    return VX_OK;
}

} // extern "C"
