/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright (c) 2026 The MiyovUI Authors
 *
 * miyov/a11y.h -- Layer 1 accessibility tree (miyov-a11y).
 *
 * The shape of this API follows the AccessKit C bridge that Phase 2
 * integrates (accesskit-c), so the Phase 2 implementation is a direct
 * translation:
 *
 *   mv_a11y_node_id            -> accesskit_node_id (uint64_t)
 *   enum mv_a11y_role          -> accesskit_role
 *   enum mv_a11y_action        -> accesskit_action
 *   mv_a11y_action_request     -> accesskit_action_request
 *   mv_a11y_action_fn          -> the adapter's action handler callback
 *   mv_a11y_tree_set_focus     -> accesskit_tree_update focus
 *   mv_a11y_tree_publish       -> build an accesskit_tree_update and push it
 *                                 to the platform adapter
 *   mv_a11y_tree_attach        -> Windows subclassing adapter (HWND) or the
 *                                 Unix AT-SPI adapter
 *
 * Threading: build and change the tree on one thread (normally the UI
 * thread). Platform adapters read it from their own threads (AT-SPI on
 * Linux; on Windows, UI Automation calls arrive on the window's thread),
 * so every function takes the tree's internal lock; none of them calls back
 * into your code while holding it.
 *
 * Typical use:
 *
 *   mv_a11y_tree_create(&tree);              before the window is shown
 *   ... add nodes, labels, bounds ...
 *   mv_a11y_tree_attach(tree, &surface);     Windows: create the window with
 *                                            MV_WINDOW_HIDDEN, attach, then
 *                                            mv_window_show
 *   loop: change nodes, then mv_a11y_tree_publish(tree) once per frame
 *
 * Publishing sends only the nodes changed since the last publish, and does
 * nothing (no allocation, no IPC) while no assistive technology is
 * listening. Without AccessKit in the build, attach returns
 * MV_ERROR_UNSUPPORTED and the in-memory tree keeps working.
 */
#ifndef MIYOV_A11Y_H
#define MIYOV_A11Y_H

#include "miyov/base.h"

#if defined(MV_STATIC)
#  define MV_A11Y_API
#elif defined(MV_BUILDING_A11Y)
#  define MV_A11Y_API MV_DLL_EXPORT
#else
#  define MV_A11Y_API MV_DLL_IMPORT
#endif

typedef struct mv_a11y_tree mv_a11y_tree;
typedef struct mv_a11y_node mv_a11y_node;

/* Stable node identifier, unique within a tree. 0 is invalid.
 * Same width and meaning as accesskit_node_id. */
typedef uint64_t mv_a11y_node_id;

/* Subset of accesskit_role used by the core widgets. */
enum mv_a11y_role {
    MV_A11Y_ROLE_UNKNOWN = 0,      /* accesskit: Unknown */
    MV_A11Y_ROLE_WINDOW = 1,       /* accesskit: Window */
    MV_A11Y_ROLE_GROUP = 2,        /* accesskit: Group */
    MV_A11Y_ROLE_BUTTON = 3,       /* accesskit: Button */
    MV_A11Y_ROLE_LABEL = 4,        /* accesskit: Label */
    MV_A11Y_ROLE_TEXT_INPUT = 5,   /* accesskit: TextInput */
    MV_A11Y_ROLE_CHECKBOX = 6,     /* accesskit: CheckBox */
    MV_A11Y_ROLE_SWITCH = 7,       /* accesskit: Switch */
    MV_A11Y_ROLE_SLIDER = 8,       /* accesskit: Slider */
    MV_A11Y_ROLE_LIST = 9,         /* accesskit: List */
    MV_A11Y_ROLE_LIST_ITEM = 10,   /* accesskit: ListItem */
    MV_A11Y_ROLE_MENU = 11,        /* accesskit: Menu */
    MV_A11Y_ROLE_MENU_ITEM = 12,   /* accesskit: MenuItem */
    MV_A11Y_ROLE_DIALOG = 13,      /* accesskit: Dialog */
    MV_A11Y_ROLE_SCROLL_VIEW = 14, /* accesskit: ScrollView */
    MV_A11Y_ROLE_COMBO_BOX = 15,   /* accesskit: ComboBox */
    MV_A11Y_ROLE_MULTILINE_TEXT_INPUT = 16, /* accesskit: MultilineTextInput */
    MV_A11Y_ROLE_DOCUMENT = 17,    /* accesskit: Document */
    MV_A11Y_ROLE_RADIO_BUTTON = 18, /* accesskit: RadioButton (CHECKED = selected) */
    MV_A11Y_ROLE_RADIO_GROUP = 19,  /* accesskit: RadioGroup */
    MV_A11Y_ROLE_TAB_LIST = 20,     /* accesskit: TabList */
    MV_A11Y_ROLE_TAB = 21,          /* accesskit: Tab (SELECTED = the current tab) */
    MV_A11Y_ROLE_TAB_PANEL = 22,    /* accesskit: TabPanel */
    MV_A11Y_ROLE_PROGRESS_BAR = 23, /* accesskit: ProgressIndicator (numeric value) */
    MV_A11Y_ROLE_TOOLTIP = 24,      /* accesskit: Tooltip */
    MV_A11Y_ROLE_TREE = 25,         /* accesskit: Tree */
    MV_A11Y_ROLE_TREE_ITEM = 26,    /* accesskit: TreeItem (level; EXPANDABLE) */
    MV_A11Y_ROLE_MENU_BAR = 27,     /* accesskit: MenuBar */
    MV_A11Y_ROLE_SPIN_BUTTON = 28,  /* accesskit: SpinButton (numeric value) */
    MV_A11Y_ROLE_SPLITTER = 29,     /* accesskit: Splitter (numeric value) */
    MV_A11Y_ROLE_IMAGE = 30,        /* accesskit: Image (label = alternative text) */
    MV_A11Y_ROLE_TABLE = 31,        /* accesskit: Table (table size) */
    MV_A11Y_ROLE_ROW = 32,          /* accesskit: Row (table index) */
    MV_A11Y_ROLE_CELL = 33,         /* accesskit: Cell (table index) */
    MV_A11Y_ROLE_COLUMN_HEADER = 34,/* accesskit: ColumnHeader (table index) */
    MV_A11Y_ROLE_GRID = 35,         /* accesskit: Grid (table size) */
    MV_A11Y_ROLE_GRID_CELL = 36,    /* accesskit: GridCell (table index) */
    MV_A11Y_ROLE_MENU_ITEM_CHECKBOX = 37, /* accesskit: MenuItemCheckBox (CHECKED) */
    /* Phase 6 widget pack 2. */
    MV_A11Y_ROLE_TOOLBAR = 38,      /* accesskit: Toolbar (orientation) */
    MV_A11Y_ROLE_STATUS = 39,       /* accesskit: Status (a polite live region) */
    MV_A11Y_ROLE_LINK = 40,         /* accesskit: Link (mv_a11y_node_set_url) */
    MV_A11Y_ROLE_ALERT = 41,        /* accesskit: Alert (an assertive live region) */
    MV_A11Y_ROLE_SEPARATOR = 42,    /* accesskit: Splitter without actions
                                       (UIA Separator, AT-SPI SEPARATOR) */
    MV_A11Y_ROLE_HEADING = 43,      /* accesskit: Heading (level) */
    MV_A11Y_ROLE_LIST_BOX = 44,     /* accesskit: ListBox (a combo box's popup) */
    MV_A11Y_ROLE_LIST_BOX_OPTION = 45 /* accesskit: ListBoxOption (SELECTED) */
};

/* How a live region announces its changes (mv_a11y_node_set_live). */
enum mv_a11y_live {
    MV_A11Y_LIVE_OFF = 0,
    MV_A11Y_LIVE_POLITE = 1,   /* read when the screen reader is idle */
    MV_A11Y_LIVE_ASSERTIVE = 2 /* read at once, interrupting */
};

/* How an editable combo box completes what is typed
 * (mv_a11y_node_set_auto_complete). */
enum mv_a11y_auto_complete {
    MV_A11Y_AUTO_COMPLETE_NONE = 0,
    MV_A11Y_AUTO_COMPLETE_INLINE = 1,
    MV_A11Y_AUTO_COMPLETE_LIST = 2, /* a list of matches pops up */
    MV_A11Y_AUTO_COMPLETE_BOTH = 3
};

/* Actions assistive technology can request (subset of accesskit_action). */
enum mv_a11y_action {
    MV_A11Y_ACTION_CLICK = 0,
    MV_A11Y_ACTION_FOCUS = 1,
    MV_A11Y_ACTION_BLUR = 2,
    MV_A11Y_ACTION_INCREMENT = 3,
    MV_A11Y_ACTION_DECREMENT = 4,
    MV_A11Y_ACTION_SCROLL_INTO_VIEW = 5,
    MV_A11Y_ACTION_SET_VALUE = 6,
    MV_A11Y_ACTION_SHOW_CONTEXT_MENU = 7,
    MV_A11Y_ACTION_SET_TEXT_SELECTION = 8, /* request.anchor / request.focus */
    MV_A11Y_ACTION_EXPAND = 9,  /* open a tree item, menu or popup */
    MV_A11Y_ACTION_COLLAPSE = 10
};

/* Layout direction of a tab list, menu bar, splitter or slider
 * (mv_a11y_node_set_orientation). */
enum mv_a11y_orientation {
    MV_A11Y_ORIENTATION_NONE = 0,
    MV_A11Y_ORIENTATION_HORIZONTAL = 1,
    MV_A11Y_ORIENTATION_VERTICAL = 2
};

/* mv_a11y_node_set_table_index: no row or no column. */
#define MV_A11Y_NO_INDEX 0xFFFFFFFFU

/* Reading direction of a text run (accesskit_text_direction). */
enum mv_a11y_text_direction {
    MV_A11Y_TEXT_LTR = 0,
    MV_A11Y_TEXT_RTL = 1
};

/* A caret position inside the text runs of one node: `character` counts
 * characters (mv_a11y_text_run.char_lengths entries) from the start of
 * run `run`, and may equal the run's char_count (after its last one). */
typedef struct mv_a11y_text_position {
    uint32_t run;
    uint32_t character;
} mv_a11y_text_position;

/*
 * Text content of a text input, document or label, the way screen readers
 * and UI Automation's TextPattern (AT-SPI Text on Linux) walk it: a list of
 * runs, normally one per visual line, each split into "characters", the
 * steps a caret makes (grapheme clusters). Maps to AccessKit TextRun nodes.
 */
typedef struct mv_a11y_text_run {
    uint32_t struct_size;        /* sizeof(mv_a11y_text_run) */
    uint32_t direction;          /* enum mv_a11y_text_direction */
    const char *text_utf8;       /* the run's text; ends with "\n" when the
                                    line ends a paragraph (not when it wraps) */
    size_t text_length;          /* bytes */
    mv_rect bounds;              /* logical pixels relative to the window
                                    client area, like node bounds */
    const uint8_t *char_lengths; /* bytes of each character; char_count
                                    entries, each >= 1, summing to
                                    text_length */
    const float *char_positions; /* NULL, or the start of each character
                                    measured from the run's leading edge
                                    (left for LTR, right for RTL) */
    const float *char_widths;    /* NULL, or the advance of each character */
    const uint8_t *word_starts;  /* NULL, or the character index at which
                                    each word starts, ascending */
    uint32_t char_count;         /* at most 255 when word_starts is used */
    uint32_t word_count;
} mv_a11y_text_run;

/* Node state. Keyboard focus is tree-level (mv_a11y_tree_set_focus), as in
 * AccessKit, so it is not a node flag. */
enum mv_a11y_state_flags {
    MV_A11Y_STATE_FOCUSABLE = 1U << 0,
    MV_A11Y_STATE_DISABLED = 1U << 1,
    MV_A11Y_STATE_CHECKED = 1U << 2,
    MV_A11Y_STATE_EXPANDED = 1U << 3,
    MV_A11Y_STATE_HIDDEN = 1U << 4,
    MV_A11Y_STATE_SELECTED = 1U << 5, /* list item / option selected */
    MV_A11Y_STATE_MODAL = 1U << 6,    /* dialog that blocks the rest */
    /* Has an expanded/collapsed state (tree items with children, menu bar
     * items, popup buttons); EXPANDED says which. Combo boxes and menu
     * items always have one. */
    MV_A11Y_STATE_EXPANDABLE = 1U << 7,
    MV_A11Y_STATE_BUSY = 1U << 8 /* content is loading or being changed
                                    (busy spinners) */
};

typedef struct mv_a11y_action_request {
    uint32_t struct_size;   /* sizeof(mv_a11y_action_request) */
    uint32_t action;        /* enum mv_a11y_action */
    mv_a11y_node_id target;
    const char *value_utf8; /* MV_A11Y_ACTION_SET_VALUE only, else NULL */
    /* MV_A11Y_ACTION_SET_TEXT_SELECTION only: the selection to make in the
     * target's text runs (anchor == focus for a caret). */
    mv_a11y_text_position anchor;
    mv_a11y_text_position focus;
} mv_a11y_action_request;

/* Called by the platform adapter when assistive technology requests an
 * action (Narrator "invoke", Orca activating a button, ...). It may run on a
 * thread other than the UI thread: post the request to your event loop
 * (your own queue, then mv_wake_event_loop) rather than touching UI
 * state directly. `request` and its strings are valid only during the call. */
typedef void (*mv_a11y_action_fn)(const mv_a11y_action_request *request,
                                  void *userdata);

MV_EXTERN_C_BEGIN

MV_A11Y_API mv_result mv_a11y_tree_create(mv_a11y_tree **out_tree);
MV_A11Y_API void mv_a11y_tree_destroy(mv_a11y_tree *tree);

/* Root node (role WINDOW), owned by the tree. */
MV_A11Y_API mv_a11y_node *mv_a11y_tree_root(mv_a11y_tree *tree);
MV_A11Y_API size_t mv_a11y_tree_node_count(const mv_a11y_tree *tree);

/* Read-only navigation (tests, inspection tools): the node with `id` (NULL
 * if none), a node's parent (NULL for the root) and its children in order.
 * Handles stay valid until the node is removed. */
MV_A11Y_API mv_a11y_node *mv_a11y_tree_find(const mv_a11y_tree *tree, mv_a11y_node_id id);
MV_A11Y_API mv_a11y_node *mv_a11y_node_parent(const mv_a11y_node *node);
MV_A11Y_API size_t mv_a11y_node_child_count(const mv_a11y_node *node);
MV_A11Y_API mv_a11y_node *mv_a11y_node_child_at(const mv_a11y_node *node, size_t index);

/* Creates a child owned by the tree. */
MV_A11Y_API mv_result mv_a11y_node_add_child(mv_a11y_node *parent,
                                             uint32_t role,
                                             mv_a11y_node **out_child);

MV_A11Y_API mv_a11y_node_id mv_a11y_node_get_id(const mv_a11y_node *node);
MV_A11Y_API uint32_t mv_a11y_node_get_role(const mv_a11y_node *node);
MV_A11Y_API mv_result mv_a11y_node_set_label(mv_a11y_node *node,
                                             const char *label_utf8);
/* Copies the label into `buffer` (NUL-terminated, truncated). Returns the
 * full label length in bytes. */
MV_A11Y_API size_t mv_a11y_node_get_label(const mv_a11y_node *node,
                                          char *buffer, size_t buffer_size);
/* Logical pixels relative to the window client area. */
MV_A11Y_API mv_result mv_a11y_node_set_bounds(mv_a11y_node *node,
                                              const mv_rect *bounds);
MV_A11Y_API mv_result mv_a11y_node_set_state(mv_a11y_node *node,
                                             uint32_t state_flags);
MV_A11Y_API uint32_t mv_a11y_node_get_state(const mv_a11y_node *node);
/* Declare that `node` supports `action` (enum mv_a11y_action). */
MV_A11Y_API mv_result mv_a11y_node_add_action(mv_a11y_node *node,
                                              uint32_t action);
MV_A11Y_API bool mv_a11y_node_supports_action(const mv_a11y_node *node,
                                              uint32_t action);

/* Keyboard focus for the whole tree; 0 clears it. */
MV_A11Y_API mv_result mv_a11y_tree_set_focus(mv_a11y_tree *tree,
                                             mv_a11y_node_id node_id);
MV_A11Y_API mv_a11y_node_id mv_a11y_tree_get_focus(const mv_a11y_tree *tree);

MV_A11Y_API mv_result mv_a11y_tree_set_action_handler(mv_a11y_tree *tree,
                                                      mv_a11y_action_fn handler,
                                                      void *userdata);
/* Deliver `request` to the action handler on the calling thread, as an
 * assistive technology request would arrive (tests and UI automation).
 * MV_ERROR_NOT_FOUND if the target node does not exist, INVALID_STATE if
 * no handler is set. */
MV_A11Y_API mv_result mv_a11y_tree_dispatch_action(mv_a11y_tree *tree,
                                                  const mv_a11y_action_request *request);

/* Optional text of the node: the current value of an input, slider or
 * combo box (VALUE), and a longer description read after the label
 * (DESCRIPTION). NULL or "" clears it. */
MV_A11Y_API mv_result mv_a11y_node_set_value(mv_a11y_node *node,
                                             const char *value_utf8);
MV_A11Y_API mv_result mv_a11y_node_set_description(mv_a11y_node *node,
                                                   const char *description_utf8);
/* Copies the VALUE text like mv_a11y_node_get_label. */
MV_A11Y_API size_t mv_a11y_node_get_value(const mv_a11y_node *node,
                                          char *buffer, size_t buffer_size);
MV_A11Y_API size_t mv_a11y_node_get_description(const mv_a11y_node *node,
                                                char *buffer, size_t buffer_size);

/* Numeric value of a slider (or progress, scroll position): UI Automation's
 * RangeValue pattern and AT-SPI's Value interface. `step` 0 means none.
 * Non-finite numbers or min > max: MV_ERROR_INVALID_ARGUMENT. */
MV_A11Y_API mv_result mv_a11y_node_set_numeric_value(mv_a11y_node *node,
                                                     double value, double min,
                                                     double max, double step);
MV_A11Y_API mv_result mv_a11y_node_clear_numeric_value(mv_a11y_node *node);
/* MV_ERROR_NOT_FOUND when the node has no numeric value. */
MV_A11Y_API mv_result mv_a11y_node_get_numeric_value(const mv_a11y_node *node,
                                                     double *out_value);

/* Place of a list item, option or radio button among its siblings, for
 * lists that publish only their visible rows (virtualized): "5 of 10000".
 * `position` counts from 1; both 0 clears it. */
MV_A11Y_API mv_result mv_a11y_node_set_position_in_set(mv_a11y_node *node,
                                                       uint32_t position,
                                                       uint32_t set_size);

/* Depth of a tree item, counting from 1 for top-level items; 0 clears it.
 * Lets a virtualized tree publish its visible rows as siblings. */
MV_A11Y_API mv_result mv_a11y_node_set_level(mv_a11y_node *node, uint32_t level);
MV_A11Y_API uint32_t mv_a11y_node_get_level(const mv_a11y_node *node);

/* The key combination that runs a menu item or button from anywhere in
 * the window, as screen readers announce it ("Ctrl+S"; UI Automation
 * AcceleratorKey), and the mnemonic key that picks it while its menu is
 * open ("F" for "&File"; AccessKey). NULL or "" clears it. */
MV_A11Y_API mv_result mv_a11y_node_set_keyboard_shortcut(mv_a11y_node *node,
                                                         const char *shortcut_utf8);
MV_A11Y_API mv_result mv_a11y_node_set_access_key(mv_a11y_node *node,
                                                  const char *key_utf8);
/* Copy like mv_a11y_node_get_label. */
MV_A11Y_API size_t mv_a11y_node_get_keyboard_shortcut(const mv_a11y_node *node,
                                                      char *buffer, size_t buffer_size);
MV_A11Y_API size_t mv_a11y_node_get_access_key(const mv_a11y_node *node,
                                               char *buffer, size_t buffer_size);

/* Tables and grids (UI Automation Table/Grid, AT-SPI Table): the TABLE or
 * GRID node gives the whole size, which a virtualized table can publish
 * while it has nodes only for the rows on screen; 0 x 0 clears it. Rows,
 * cells and column headers give their place from 0 (MV_A11Y_NO_INDEX:
 * none, e.g. the column of a row). */
MV_A11Y_API mv_result mv_a11y_node_set_table_size(mv_a11y_node *node, uint32_t row_count,
                                                  uint32_t column_count);
MV_A11Y_API mv_result mv_a11y_node_set_table_index(mv_a11y_node *node, uint32_t row_index,
                                                   uint32_t column_index);
/* MV_ERROR_NOT_FOUND when the node has no index. */
MV_A11Y_API mv_result mv_a11y_node_get_table_index(const mv_a11y_node *node,
                                                   uint32_t *out_row_index,
                                                   uint32_t *out_column_index);

/* enum mv_a11y_orientation. */
MV_A11Y_API mv_result mv_a11y_node_set_orientation(mv_a11y_node *node, uint32_t orientation);
MV_A11Y_API uint32_t mv_a11y_node_get_orientation(const mv_a11y_node *node);

/* Live regions (status bars, toasts, alerts): changes to the node's label,
 * value or descendants are announced without moving focus (UI Automation
 * LiveSetting and LiveRegionChanged, AT-SPI live). enum mv_a11y_live. */
MV_A11Y_API mv_result mv_a11y_node_set_live(mv_a11y_node *node, uint32_t live);
MV_A11Y_API uint32_t mv_a11y_node_get_live(const mv_a11y_node *node);

/* Target of a LINK node, e.g. "https://example.org/" (UI Automation Value,
 * AT-SPI Hyperlink). NULL or "" clears it. Copy like mv_a11y_node_get_label. */
MV_A11Y_API mv_result mv_a11y_node_set_url(mv_a11y_node *node, const char *url_utf8);
MV_A11Y_API size_t mv_a11y_node_get_url(const mv_a11y_node *node, char *buffer, size_t buffer_size);

/* The language of the node's texts, a BCP 47 tag ("de", "pt-BR",
 * "uz-Latn"), so that screen readers pick a matching voice (UI Automation
 * Culture, AT-SPI Locale and the "language" text attribute). Descendants
 * without a language of their own inherit it: set the app's language on
 * the root. NULL or "" clears it. Anything else that does not look like a
 * tag: MV_ERROR_INVALID_ARGUMENT. get copies the node's own tag, not an
 * inherited one, like mv_a11y_node_get_label. */
MV_A11Y_API mv_result mv_a11y_node_set_language(mv_a11y_node *node, const char *language);
MV_A11Y_API size_t mv_a11y_node_get_language(const mv_a11y_node *node, char *buffer, size_t buffer_size);

/* enum mv_a11y_auto_complete, for an editable COMBO_BOX or its TEXT_INPUT. */
MV_A11Y_API mv_result mv_a11y_node_set_auto_complete(mv_a11y_node *node, uint32_t mode);
MV_A11Y_API uint32_t mv_a11y_node_get_auto_complete(const mv_a11y_node *node);

/* Replaces the node's text runs (copied); count 0 removes them. Give runs
 * to every TEXT_INPUT, MULTILINE_TEXT_INPUT and DOCUMENT node: without
 * them it has no text pattern, so screen readers cannot read it by
 * character, word or line, and Accessibility Insights reports
 * ControlShouldSupportTextPattern. Returns MV_ERROR_INVALID_ARGUMENT for
 * invalid UTF-8, lengths that do not add up, a character cut in the middle
 * of a UTF-8 sequence, or word starts out of order. A selection that no
 * longer fits is cleared. */
MV_A11Y_API mv_result mv_a11y_node_set_text_runs(mv_a11y_node *node,
                                                 const mv_a11y_text_run *runs,
                                                 uint32_t count);
MV_A11Y_API uint32_t mv_a11y_node_get_text_run_count(const mv_a11y_node *node);

/* The caret (anchor == focus) or selection inside the node's text runs;
 * MV_ERROR_INVALID_ARGUMENT if a position is past them. clear removes it. */
MV_A11Y_API mv_result mv_a11y_node_set_text_selection(mv_a11y_node *node,
                                                      mv_a11y_text_position anchor,
                                                      mv_a11y_text_position focus);
MV_A11Y_API mv_result mv_a11y_node_clear_text_selection(mv_a11y_node *node);
/* MV_ERROR_NOT_FOUND when the node has no selection. */
MV_A11Y_API mv_result mv_a11y_node_get_text_selection(const mv_a11y_node *node,
                                                      mv_a11y_text_position *out_anchor,
                                                      mv_a11y_text_position *out_focus);

/* Removes `node` and all its descendants from the tree (the root cannot be
 * removed). The handles become invalid. If the focus was inside, it moves
 * to the root. */
MV_A11Y_API mv_result mv_a11y_node_remove(mv_a11y_node *node);

/* Moves `node` and its descendants under `new_parent`, before child
 * position `index` (SIZE_MAX: last), in the same tree or another one (a
 * widget moved to another window). The handles stay valid; in another tree
 * the moved nodes get new ids (read them again with mv_a11y_node_get_id).
 * `new_parent` must not be inside the moved subtree; the root cannot move.
 * If the focus was inside and the tree changes, it moves to the old tree's
 * root. */
MV_A11Y_API mv_result mv_a11y_node_move(mv_a11y_node *node, mv_a11y_node *new_parent, size_t index);

/* Physical pixels per logical pixel (mv_surface_desc.dpi_scale); node
 * bounds are logical and scaled by this when published. attach takes the
 * initial value from the surface; call again on MV_EVENT_DPI_CHANGED. */
MV_A11Y_API mv_result mv_a11y_tree_set_scale(mv_a11y_tree *tree, float dpi_scale);

/* Linux (X11) only, ignored elsewhere: the window's position on screen in
 * physical pixels, outer = frame included, inner = client area. AT-SPI
 * reports node positions relative to it. Take both from
 * mv_window_get_screen_bounds() (outer = frame, inner = client) after
 * attaching and on every MV_EVENT_MOVE. Without it (Wayland, where window
 * positions are unknown to clients) AT-SPI positions are window-relative. */
MV_A11Y_API mv_result mv_a11y_tree_set_window_bounds(mv_a11y_tree *tree,
                                                     const mv_rect *outer,
                                                     const mv_rect *inner);

/* Linux only, ignored on Windows (the adapter sees WM_SETFOCUS itself):
 * whether the window has keyboard focus (MV_EVENT_FOCUS). */
MV_A11Y_API mv_result mv_a11y_tree_set_window_focused(mv_a11y_tree *tree,
                                                      bool focused);

/* Binds the tree to a native window through the AccessKit platform adapter:
 *   MV_SURFACE_WIN32    UI Automation provider for the HWND (subclasses
 *                       its window procedure). Call on the window's thread
 *                       BEFORE the window is first shown (create it with
 *                       MV_WINDOW_HIDDEN, then mv_window_show); returns
 *                       MV_ERROR_INVALID_STATE if it is already visible.
 *                       UI Automation calls the provider on its own
 *                       threads, which take the process DPI awareness, so
 *                       if the process has none yet (no manifest entry)
 *                       attach makes it per-monitor v2, like the window;
 *                       otherwise bounds come out virtualized (scaled
 *                       down) at display scales other than 100%.
 *   MV_SURFACE_X11,
 *   MV_SURFACE_WAYLAND  AT-SPI over D-Bus (one adapter thread that sleeps
 *                       until a screen reader talks to it).
 * Returns MV_ERROR_UNSUPPORTED for other kinds or when built without
 * AccessKit, MV_ERROR_ALREADY_EXISTS if already attached. */
MV_A11Y_API mv_result mv_a11y_tree_attach(mv_a11y_tree *tree,
                                          const mv_surface_desc *surface);
/* Unbinds the platform adapter (also done by mv_a11y_tree_destroy). */
MV_A11Y_API mv_result mv_a11y_tree_detach(mv_a11y_tree *tree);

/* True while an assistive technology is reading the tree. */
MV_A11Y_API bool mv_a11y_tree_is_active(const mv_a11y_tree *tree);

/* Pushes the nodes changed since the last publish (and focus changes) to
 * the platform adapter as one AccessKit tree update. Cheap when nothing
 * changed or nobody listens. MV_OK when not attached. */
MV_A11Y_API mv_result mv_a11y_tree_publish(mv_a11y_tree *tree);

/* Number of nodes waiting for the next publish (for tests and tooling). */
MV_A11Y_API size_t mv_a11y_tree_pending_count(const mv_a11y_tree *tree);

MV_EXTERN_C_END

#endif /* MIYOV_A11Y_H */
