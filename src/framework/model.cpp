// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// miyov-ui (Layer 2), Phase 6: model/view data binding.
//
// A mv_model is a table of text rows, optionally nested (a tree). Views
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

namespace miyov::ui {

struct ModelBinding {
    mv_widget *widget = nullptr;
    mv_model *model = nullptr;
    mv_signal *row_signal = nullptr;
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

const std::string &cell(const mv_model::Row &r, uint32_t column) {
    static const std::string empty;
    return column < r.cells.size() ? r.cells[column] : empty;
}

std::vector<uint32_t> &children_of(mv_model &m, uint32_t parent) {
    return parent == 0 ? m.top : m.rows.at(parent).children;
}

bool row_matches(const mv_model &m, const mv_model::Row &r) {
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
void sort_ids(const mv_model &m, std::vector<uint32_t> &ids) {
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
bool compute_shown(mv_model &m, uint32_t id) {
    mv_model::Row &r = m.rows.at(id);
    bool any = row_matches(m, r);
    for (const uint32_t c : r.children) {
        any = compute_shown(m, c) || any;
    }
    m.shown[id] = any;
    return any;
}

void recompute(mv_model &m) {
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
        mv_signal_set_number(m.count_signal, static_cast<double>(m.visible.size()));
    }
}

// ---- views ----------------------------------------------------------------------

size_t list_text(size_t index, char *buffer, size_t size, void *userdata) {
    auto *b = static_cast<ModelBinding *>(userdata);
    const mv_model &m = *b->model;
    if (index >= m.visible.size()) {
        return copy_out(std::string(), buffer, size);
    }
    return copy_out(cell(m.rows.at(m.visible[index]), m.display_column), buffer, size);
}

size_t table_text(size_t row, size_t column, char *buffer, size_t size, void *userdata) {
    auto *b = static_cast<ModelBinding *>(userdata);
    const mv_model &m = *b->model;
    if (row >= m.visible.size() || column > 0xFFFFFFFFU) {
        return copy_out(std::string(), buffer, size);
    }
    return copy_out(cell(m.rows.at(m.visible[row]), static_cast<uint32_t>(column)), buffer, size);
}

long visible_index(const mv_model &m, uint32_t row) {
    const auto it = std::find(m.visible.begin(), m.visible.end(), row);
    return it == m.visible.end() ? -1 : static_cast<long>(it - m.visible.begin());
}

void add_tree_nodes(ModelBinding &b, uint32_t row, uint32_t parent_node) {
    mv_model &m = *b.model;
    const auto shown = m.shown.find(row);
    if (shown == m.shown.end() || !shown->second) {
        return;
    }
    const mv_model::Row &r = m.rows.at(row);
    uint32_t node = 0;
    if (mv_tree_view_add_node(b.widget, parent_node, cell(r, m.display_column).c_str(), &node) != MV_OK) {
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
        mv_signal_set_number(b.row_signal, static_cast<double>(b.selected));
        b.syncing = false;
    }
}

// Show the binding's selected row in the widget (no ON_CHANGE).
void push_selection(ModelBinding &b) {
    mv_widget *w = b.widget;
    mv_model &m = *b.model;
    b.syncing = true;
    switch (w->kind) {
    case MV_WIDGET_TREE_VIEW: {
        const auto it = b.row_node.find(b.selected);
        w->set_value(it == b.row_node.end() ? 0.0 : static_cast<double>(it->second), false);
        break;
    }
    case MV_WIDGET_COMBO_BOX:
        if (b.selected != 0 && m.rows.count(b.selected) != 0U) {
            mv_widget_set_text(w, cell(m.rows.at(b.selected), m.display_column).c_str());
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
    mv_widget *w = b.widget;
    mv_model &m = *b.model;
    if (b.selected != 0 && (m.rows.count(b.selected) == 0U)) {
        b.selected = 0;
    }
    b.syncing = true;
    switch (w->kind) {
    case MV_WIDGET_LIST_VIEW:
        mv_list_view_set_source(w, m.visible.size(), list_text, &b);
        break;
    case MV_WIDGET_TABLE:
        mv_table_set_source(w, m.visible.size(), table_text, &b);
        break;
    case MV_WIDGET_TREE_VIEW: {
        // Keep which rows are open across the rebuild.
        for (const auto &[node, row] : b.node_row) {
            if (mv_tree_view_is_expanded(w, node)) {
                b.expanded.insert(row);
            } else {
                b.expanded.erase(row);
            }
        }
        mv_tree_view_clear(w);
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
                mv_tree_view_set_expanded(w, n->second, true);
            }
            ++it;
        }
        if (!m.filter_text.empty()) {
            // Filtering opens the ancestors of matches.
            for (const auto &[node, row] : b.node_row) {
                if (!m.rows.at(row).children.empty()) {
                    mv_tree_view_set_expanded(w, node, true);
                }
            }
        }
        break;
    }
    case MV_WIDGET_DROPDOWN:
    case MV_WIDGET_COMBO_BOX: {
        std::string text;
        if (w->kind == MV_WIDGET_COMBO_BOX) {
            text = w->text;
        }
        mv_widget_clear_items(w);
        for (const uint32_t r : m.visible) {
            mv_widget_add_item(w, cell(m.rows.at(r), m.display_column).c_str());
        }
        if (w->kind == MV_WIDGET_COMBO_BOX && w->text != text) {
            mv_widget_set_text(w, text.c_str());
        }
        break;
    }
    default:
        break;
    }
    b.syncing = false;
    push_selection(b);
}

void notify(mv_model &m, uint32_t change, uint32_t row) {
    ++m.notifying;
    const std::vector<mv_widget *> views = m.views;
    for (mv_widget *w : views) {
        if (std::find(m.views.begin(), m.views.end(), w) == m.views.end() || !w->model_binding) {
            continue;
        }
        ModelBinding &b = *w->model_binding;
        const uint32_t before = b.selected;
        // Lists and tables read cells on demand, but cache the rows on screen
        // (text and accessibility names): refresh_view drops that cache.
        if (change == MV_MODEL_CELLS_CHANGED && w->kind == MV_WIDGET_TREE_VIEW &&
                   b.row_node.count(row) != 0U && m.filter_text.empty() && m.sort_column < 0) {
            b.syncing = true;
            mv_tree_view_set_node_text(w, b.row_node.at(row), cell(m.rows.at(row), m.display_column).c_str());
            b.syncing = false;
        } else {
            refresh_view(b);
        }
        if (b.selected != before) {
            write_row_signal(b);
            w->emit(MV_WIDGET_EVENT_SELECT);
        }
    }
    const std::vector<mv_model::Subscriber> subs = m.subscribers;
    for (const auto &s : subs) {
        const bool alive = std::any_of(m.subscribers.begin(), m.subscribers.end(),
                                       [&s](const mv_model::Subscriber &x) { return x.id == s.id; });
        if (alive && s.fn != nullptr) {
            s.fn(&m, change, row, s.userdata);
        }
    }
    --m.notifying;
}

void changed(mv_model &m, uint32_t change, uint32_t row) {
    recompute(m);
    notify(m, change, row);
}

void filter_changed(mv_signal *s, void *userdata) {
    auto *m = static_cast<mv_model *>(userdata);
    std::string text = s->kind == MV_SIGNAL_TEXT ? s->text : std::string();
    text = fold(text);
    if (text == m->filter_text) {
        return;
    }
    m->filter_text = std::move(text);
    changed(*m, MV_MODEL_RESET, 0);
}

void row_signal_changed(mv_signal *s, void *userdata) {
    auto *b = static_cast<ModelBinding *>(userdata);
    if (b->syncing) {
        return;
    }
    const double v = mv_signal_get_number(s);
    const uint32_t row = v >= 1.0 && v <= 4294967295.0 ? static_cast<uint32_t>(v) : 0U;
    if (row == b->selected || (row != 0 && b->model->rows.count(row) == 0U)) {
        return;
    }
    b->selected = row;
    push_selection(*b);
    b->widget->emit(MV_WIDGET_EVENT_SELECT);
}

void unbind_view(mv_widget *w) {
    if (!w->model_binding) {
        return;
    }
    ModelBinding &b = *w->model_binding;
    if (b.row_signal != nullptr) {
        mv_signal_unsubscribe(b.row_signal, b.row_subscription);
    }
    mv_model *m = b.model;
    if (m != nullptr) {
        m->views.erase(std::remove(m->views.begin(), m->views.end(), w), m->views.end());
    }
    w->model_binding.reset();
}

void erase_subtree(mv_model &m, uint32_t id) {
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
void model_view_changed(mv_widget *w) {
    if (!w->model_binding || w->model_binding->syncing) {
        return;
    }
    ModelBinding &b = *w->model_binding;
    const mv_model &m = *b.model;
    uint32_t row = 0;
    if (w->kind == MV_WIDGET_TREE_VIEW) {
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
    w->emit(MV_WIDGET_EVENT_SELECT);
}

void model_widget_gone(App &app, mv_widget *w) {
    (void)app;
    unbind_view(w);
}

void model_signal_gone(App &app, mv_signal *s) {
    for (auto &m : app.models) {
        if (m->filter == s) {
            m->filter = nullptr;
            m->filter_subscription = 0;
        }
        for (mv_widget *w : m->views) {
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
        mv_model_destroy(app.models.back().get());
    }
}

} // namespace miyov::ui

using miyov::ui::App;

extern "C" {

mv_result mv_model_create(mv_app *app, uint32_t column_count, mv_model **out_model) {
    if (out_model != nullptr) {
        *out_model = nullptr;
    }
    if (app == nullptr || out_model == nullptr || column_count == 0 || column_count > 1024) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    try {
        auto m = std::make_unique<mv_model>();
        m->app = app;
        m->columns = column_count;
        m->titles.resize(column_count);
        *out_model = m.get();
        app->models.push_back(std::move(m));
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    return MV_OK;
}

void mv_model_destroy(mv_model *model) {
    if (model == nullptr) {
        return;
    }
    App &app = *model->app;
    while (!model->views.empty()) {
        mv_widget *view = model->views.back();
        miyov::ui::unbind_view(view);
        // Lists and tables read rows through the binding: they empty.
        // Trees, dropdowns and combo boxes keep their own copies.
        if (view->kind == MV_WIDGET_LIST_VIEW) {
            mv_list_view_set_source(view, 0, nullptr, nullptr);
        } else if (view->kind == MV_WIDGET_TABLE) {
            mv_table_set_source(view, 0, nullptr, nullptr);
        }
    }
    if (model->filter != nullptr) {
        mv_signal_unsubscribe(model->filter, model->filter_subscription);
        model->filter = nullptr;
    }
    if (model->count_signal != nullptr) {
        mv_signal *s = model->count_signal;
        model->count_signal = nullptr;
        mv_signal_destroy(s);
    }
    auto it = std::find_if(app.models.begin(), app.models.end(),
                           [model](const std::unique_ptr<mv_model> &p) { return p.get() == model; });
    if (it != app.models.end()) {
        app.models.erase(it);
    }
}

uint32_t mv_model_column_count(const mv_model *model) { return model != nullptr ? model->columns : 0U; }

mv_result mv_model_set_column_title(mv_model *model, uint32_t column, const char *title_utf8) {
    if (model == nullptr || column >= model->columns) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    model->titles[column] = title_utf8 != nullptr ? title_utf8 : "";
    return MV_OK;
}

mv_result mv_model_set_display_column(mv_model *model, uint32_t column) {
    if (model == nullptr || column >= model->columns) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (model->display_column != column) {
        model->display_column = column;
        miyov::ui::changed(*model, MV_MODEL_RESET, 0);
    }
    return MV_OK;
}

mv_result mv_model_insert_row(mv_model *model, uint32_t parent_id, size_t index, const char *const *cells_utf8,
                              uint32_t cell_count, uint32_t *out_row_id) {
    if (out_row_id != nullptr) {
        *out_row_id = 0;
    }
    if (model == nullptr || (cell_count > 0 && cells_utf8 == nullptr) || cell_count > model->columns ||
        (parent_id != 0 && model->rows.count(parent_id) == 0U)) {
        return model == nullptr || parent_id == 0 || model->rows.count(parent_id) != 0U ? MV_ERROR_INVALID_ARGUMENT
                                                                                       : MV_ERROR_NOT_FOUND;
    }
    if (model->next_id == 0) {
        return MV_ERROR_OUT_OF_MEMORY; // ids exhausted
    }
    try {
        mv_model::Row r;
        r.id = model->next_id;
        r.parent = parent_id;
        r.seq = model->next_seq;
        r.cells.resize(model->columns);
        for (uint32_t i = 0; i < cell_count; ++i) {
            r.cells[i] = cells_utf8[i] != nullptr ? cells_utf8[i] : "";
        }
        std::vector<uint32_t> &siblings = miyov::ui::children_of(*model, parent_id);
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
        return MV_ERROR_OUT_OF_MEMORY;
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
        const bool matches = miyov::ui::row_matches(*model, model->rows.at(id));
        try {
            model->shown[id] = matches;
            if (matches) {
                model->visible.push_back(id);
            }
        } catch (const std::bad_alloc &) {
            miyov::ui::changed(*model, MV_MODEL_ROWS_INSERTED, id);
            return MV_OK;
        }
        if (model->count_signal != nullptr) {
            mv_signal_set_number(model->count_signal, static_cast<double>(model->visible.size()));
        }
        miyov::ui::notify(*model, MV_MODEL_ROWS_INSERTED, id);
        return MV_OK;
    }
    miyov::ui::changed(*model, MV_MODEL_ROWS_INSERTED, id);
    return MV_OK;
}

mv_result mv_model_remove_row(mv_model *model, uint32_t row_id) {
    if (model == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    auto it = model->rows.find(row_id);
    if (it == model->rows.end()) {
        return MV_ERROR_NOT_FOUND;
    }
    std::vector<uint32_t> &siblings = miyov::ui::children_of(*model, it->second.parent);
    siblings.erase(std::remove(siblings.begin(), siblings.end(), row_id), siblings.end());
    miyov::ui::erase_subtree(*model, row_id);
    miyov::ui::changed(*model, MV_MODEL_ROWS_REMOVED, row_id);
    return MV_OK;
}

mv_result mv_model_clear(mv_model *model) {
    if (model == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    model->rows.clear();
    model->top.clear();
    miyov::ui::changed(*model, MV_MODEL_RESET, 0);
    return MV_OK;
}

mv_result mv_model_set_cell(mv_model *model, uint32_t row_id, uint32_t column, const char *text_utf8) {
    if (model == nullptr || column >= model->columns) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    auto it = model->rows.find(row_id);
    if (it == model->rows.end()) {
        return MV_ERROR_NOT_FOUND;
    }
    const std::string text = text_utf8 != nullptr ? text_utf8 : "";
    if (it->second.cells[column] == text) {
        return MV_OK;
    }
    try {
        it->second.cells[column] = text;
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    // Filter or sort may move the row: a full refresh; otherwise only the cell.
    const bool moves = !model->filter_text.empty() || model->sort_column == static_cast<int32_t>(column);
    miyov::ui::changed(*model, moves ? MV_MODEL_RESET : MV_MODEL_CELLS_CHANGED, moves ? 0 : row_id);
    return MV_OK;
}

size_t mv_model_get_cell(const mv_model *model, uint32_t row_id, uint32_t column, char *buffer,
                         size_t buffer_size) {
    if (model == nullptr || column >= model->columns) {
        return miyov::ui::copy_out(std::string(), buffer, buffer_size);
    }
    const auto it = model->rows.find(row_id);
    if (it == model->rows.end()) {
        return miyov::ui::copy_out(std::string(), buffer, buffer_size);
    }
    return miyov::ui::copy_out(it->second.cells[column], buffer, buffer_size);
}

size_t mv_model_child_count(const mv_model *model, uint32_t parent_id) {
    if (model == nullptr) {
        return 0;
    }
    if (parent_id == 0) {
        return model->top.size();
    }
    const auto it = model->rows.find(parent_id);
    return it == model->rows.end() ? 0 : it->second.children.size();
}

uint32_t mv_model_child_at(const mv_model *model, uint32_t parent_id, size_t index) {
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

uint32_t mv_model_parent(const mv_model *model, uint32_t row_id) {
    if (model == nullptr) {
        return 0;
    }
    const auto it = model->rows.find(row_id);
    return it == model->rows.end() ? 0U : it->second.parent;
}

bool mv_model_contains(const mv_model *model, uint32_t row_id) {
    return model != nullptr && model->rows.count(row_id) != 0U;
}

mv_result mv_model_sort(mv_model *model, int32_t column, bool descending) {
    if (model == nullptr || column >= static_cast<int32_t>(model->columns)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    model->sort_column = column < 0 ? -1 : column;
    model->sort_descending = descending;
    // Lists and tables show `visible` in order: sort the top level; trees
    // sort each level as they are built.
    miyov::ui::sort_ids(*model, model->top);
    miyov::ui::changed(*model, MV_MODEL_RESET, 0);
    return MV_OK;
}

mv_result mv_model_set_filter(mv_model *model, mv_signal *text_signal, int32_t column) {
    if (model == nullptr || column >= static_cast<int32_t>(model->columns) ||
        (text_signal != nullptr && (text_signal->app != model->app || text_signal->kind != MV_SIGNAL_TEXT))) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    if (model->filter != nullptr) {
        mv_signal_unsubscribe(model->filter, model->filter_subscription);
        model->filter = nullptr;
        model->filter_subscription = 0;
    }
    model->filter_column = column < 0 ? -1 : column;
    if (text_signal != nullptr) {
        const mv_result r = mv_signal_subscribe(text_signal, miyov::ui::filter_changed, model,
                                                &model->filter_subscription);
        if (r != MV_OK) {
            return r;
        }
        model->filter = text_signal;
    }
    model->filter_text = text_signal != nullptr ? miyov::ui::fold(text_signal->text) : std::string();
    miyov::ui::changed(*model, MV_MODEL_RESET, 0);
    return MV_OK;
}

size_t mv_model_visible_count(const mv_model *model) { return model != nullptr ? model->visible.size() : 0; }

uint32_t mv_model_visible_at(const mv_model *model, size_t index) {
    return model != nullptr && index < model->visible.size() ? model->visible[index] : 0U;
}

mv_signal *mv_model_count_signal(mv_model *model) {
    if (model == nullptr) {
        return nullptr;
    }
    if (model->count_signal == nullptr) {
        mv_signal_create_number(static_cast<mv_app *>(model->app), static_cast<double>(model->visible.size()), &model->count_signal);
    }
    return model->count_signal;
}

mv_result mv_model_subscribe(mv_model *model, mv_model_fn callback, void *userdata, uint32_t *out_subscription_id) {
    if (out_subscription_id != nullptr) {
        *out_subscription_id = 0;
    }
    if (model == nullptr || callback == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    try {
        const uint32_t id = model->next_subscription++;
        model->subscribers.push_back(mv_model::Subscriber{id, callback, userdata});
        if (out_subscription_id != nullptr) {
            *out_subscription_id = id;
        }
    } catch (const std::bad_alloc &) {
        return MV_ERROR_OUT_OF_MEMORY;
    }
    return MV_OK;
}

mv_result mv_model_unsubscribe(mv_model *model, uint32_t subscription_id) {
    if (model == nullptr) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    auto &s = model->subscribers;
    const auto it = std::find_if(s.begin(), s.end(),
                                 [subscription_id](const mv_model::Subscriber &x) { return x.id == subscription_id; });
    if (it == s.end()) {
        return MV_ERROR_NOT_FOUND;
    }
    s.erase(it);
    return MV_OK;
}

mv_result mv_widget_set_model(mv_widget *widget, mv_model *model) {
    if (widget == nullptr || (model != nullptr && model->app != &widget->window->app)) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    switch (widget->kind) {
    case MV_WIDGET_LIST_VIEW:
    case MV_WIDGET_TABLE:
    case MV_WIDGET_TREE_VIEW:
    case MV_WIDGET_DROPDOWN:
    case MV_WIDGET_COMBO_BOX:
        break;
    default:
        return MV_ERROR_UNSUPPORTED;
    }
    if (widget->model_binding && widget->model_binding->model == model) {
        return MV_OK;
    }
    mv_signal *row_signal = widget->model_binding ? widget->model_binding->row_signal : nullptr;
    miyov::ui::unbind_view(widget);
    // The old source read through the binding just freed.
    if (widget->kind == MV_WIDGET_LIST_VIEW) {
        mv_list_view_set_source(widget, 0, nullptr, nullptr);
    } else if (widget->kind == MV_WIDGET_TABLE) {
        mv_table_set_source(widget, 0, nullptr, nullptr);
    }
    if (model == nullptr) {
        return MV_OK;
    }
    try {
        widget->model_binding.reset(new miyov::ui::ModelBinding());
        model->views.push_back(widget);
    } catch (const std::bad_alloc &) {
        widget->model_binding.reset();
        return MV_ERROR_OUT_OF_MEMORY;
    }
    miyov::ui::ModelBinding &b = *widget->model_binding;
    b.widget = widget;
    b.model = model;
    if (widget->kind == MV_WIDGET_TABLE && mv_table_column_count(widget) == 0) {
        for (uint32_t c = 0; c < model->columns; ++c) {
            mv_table_add_column(widget, model->titles[c].c_str(), 0.0f);
        }
    }
    miyov::ui::refresh_view(b);
    if (row_signal != nullptr) {
        mv_widget_bind_model_row(widget, row_signal);
    }
    return MV_OK;
}

mv_model *mv_widget_get_model(const mv_widget *widget) {
    return widget != nullptr && widget->model_binding ? widget->model_binding->model : nullptr;
}

uint32_t mv_widget_get_model_row(const mv_widget *widget) {
    return widget != nullptr && widget->model_binding ? widget->model_binding->selected : 0U;
}

mv_result mv_widget_select_model_row(mv_widget *widget, uint32_t row_id) {
    if (widget == nullptr || !widget->model_binding) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    miyov::ui::ModelBinding &b = *widget->model_binding;
    if (row_id != 0 && b.model->rows.count(row_id) == 0U) {
        return MV_ERROR_NOT_FOUND;
    }
    if (b.selected == row_id) {
        return MV_OK;
    }
    b.selected = row_id;
    miyov::ui::push_selection(b);
    miyov::ui::write_row_signal(b);
    widget->emit(MV_WIDGET_EVENT_SELECT);
    return MV_OK;
}

mv_result mv_widget_bind_model_row(mv_widget *widget, mv_signal *signal) {
    if (widget == nullptr || !widget->model_binding ||
        (signal != nullptr && (signal->kind != MV_SIGNAL_NUMBER || signal->app != &widget->window->app))) {
        return MV_ERROR_INVALID_ARGUMENT;
    }
    miyov::ui::ModelBinding &b = *widget->model_binding;
    if (b.row_signal != nullptr) {
        mv_signal_unsubscribe(b.row_signal, b.row_subscription);
        b.row_signal = nullptr;
        b.row_subscription = 0;
    }
    if (signal == nullptr) {
        return MV_OK;
    }
    const mv_result r = mv_signal_subscribe(signal, miyov::ui::row_signal_changed, &b, &b.row_subscription);
    if (r != MV_OK) {
        return r;
    }
    b.row_signal = signal;
    miyov::ui::row_signal_changed(signal, &b); // the signal leads
    return MV_OK;
}

} // extern "C"
