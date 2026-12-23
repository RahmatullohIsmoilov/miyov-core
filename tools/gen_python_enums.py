#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright (c) 2026 The MiyovUI Authors
"""Write bindings/python/miyov/_enums.py from the C enums in include/miyov.

    python tools/gen_python_enums.py            write the file
    python tools/gen_python_enums.py --check    exit 1 if it is out of date

Run it after adding an enum value to a public header. The test
python.enums runs --check.
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "bindings", "python", "miyov", "_enums.py")

# Python class, header, C enum, prefix to drop, is a set of flags, docstring.
ENUMS = [
    # Both modes.
    ("Key", "window", "mv_key", "MV_KEY_", False, "Physical keys, named after the US layout (``D0`` to ``D9`` are the digits)."),
    ("Mod", "window", "mv_modifier_flags", "MV_MOD_", True, "Modifier keys held during an event."),
    ("MouseButton", "window", "mv_mouse_button", "MV_MOUSE_", False, "Mouse buttons."),
    ("Chrome", "window", "mv_chrome_preset", "MV_CHROME_", False, "Title bar and window button styles."),
    ("DragAction", "window", "mv_drag_action", "MV_DRAG_ACTION_", True, "What a drop does with the data."),
    ("DragFormat", "window", "mv_drag_format", "MV_DRAG_FORMAT_", True, "What dragged data holds."),
    ("FileDialog", "desktop", "mv_file_dialog_kind", "MV_FILE_DIALOG_", False, "File dialog kinds."),
    ("MessageIcon", "desktop", "mv_message_icon", "MV_MESSAGE_", False, "Message box icons."),
    ("MessageButtons", "desktop", "mv_message_buttons", "MV_MESSAGE_BUTTONS_", False, "Message box button sets."),
    ("MessageButton", "desktop", "mv_message_button", "MV_MESSAGE_BUTTON_", False, "The button that closed a message box."),
    # Library mode.
    ("EventType", "window", "mv_event_type", "MV_EVENT_", False, "Window event types."),
    ("WindowFlag", "window", "mv_window_flags", "MV_WINDOW_", True, "Window creation flags."),
    ("Backend", "render", "mv_render_backend", "MV_RENDER_BACKEND_", False, "Renderers a Canvas can use."),
    ("FontWeight", "text", "mv_font_weight", "MV_FONT_WEIGHT_", False, "Named font weights (any number from 1 to 1000 works)."),
    ("TextAlign", "text", "mv_text_align", "MV_TEXT_ALIGN_", False, "How lines sit inside a text layout."),
    ("CaretMotion", "text", "mv_caret_motion", "MV_CARET_", False, "Ways to move a caret in a text layout."),
    ("Result", "base", "mv_result_code", "MV_", False, "Status codes in dialog and print results."),
    ("TrayEventType", "desktop", "mv_tray_event_type", "MV_TRAY_EVENT_", False, "Tray icon events."),
    ("TrayStatus", "desktop", "mv_tray_status", "MV_TRAY_STATUS_", False, "Whether the desktop shows a tray icon."),
    ("TrayItem", "desktop", "mv_tray_item_flags", "MV_TRAY_ITEM_", True, "Tray menu item flags."),
    ("NotificationEventType", "desktop", "mv_notification_event_type", "MV_NOTIFICATION_EVENT_", False, "Notification events."),
    ("Urgency", "desktop", "mv_notification_urgency", "MV_NOTIFICATION_", False, "Notification urgency."),
    ("ColorScheme", "desktop", "mv_appearance_scheme", "MV_APPEARANCE_SCHEME_", False, "The desktop's light or dark preference."),
    # Framework mode.
    ("Easing", "ui", "mv_easing", "MV_EASE_", False, "Easing curves of animations."),
    ("Animate", "ui", "mv_animation_property", "MV_ANIMATE_", False, "What ``Widget.animate`` changes."),
    ("Transition", "ui", "mv_transition", "MV_TRANSITION_", False, "How a widget appears and disappears."),
    ("Animations", "ui", "mv_animation_mode", "MV_ANIMATIONS_", False, "Whether an app's animations run."),
    ("Follow", "ui", "mv_follow_system_flags", "MV_FOLLOW_", True, "Desktop settings an app follows."),
    ("Completion", "ui", "mv_combo_completion", "MV_COMBO_", False, "How a ComboBox filters its suggestions."),
    ("ImageFit", "ui", "mv_image_fit", "MV_IMAGE_FIT_", False, "How an image fills its widget."),
    ("ModelChange", "ui", "mv_model_change", "MV_MODEL_", False, "What changed in a Model."),
    ("Role", "a11y", "mv_a11y_role", "MV_A11Y_ROLE_", False, "What a screen reader calls a widget."),
    ("State", "a11y", "mv_a11y_state_flags", "MV_A11Y_STATE_", True, "Accessibility states."),
    ("Action", "a11y", "mv_a11y_action", "MV_A11Y_ACTION_", False, "Actions a screen reader can ask for."),
    ("Plural", "i18n", "mv_plural_category", "MV_PLURAL_", False, "CLDR plural categories."),
    ("DateStyle", "i18n", "mv_date_style", "MV_DATE_", False, "Date format lengths."),
    ("NameWidth", "i18n", "mv_name_width", "MV_NAME_", False, "Month and weekday name lengths."),
    # Private to the package.
    ("_Kind", "ui", "mv_widget_kind", "MV_WIDGET_", False, "Widget kinds."),
    ("_WidgetEvent", "ui", "mv_widget_event", "MV_WIDGET_EVENT_", False, "Widget notifications."),
    ("_Prop", "ui", "mv_widget_property", "MV_WIDGET_PROP_", False, "Bindable widget properties."),
    ("_MenuFlag", "ui", "mv_menu_item_flags", "MV_MENU_ITEM_", True, "Menu item flags."),
]


def enum_values(header, name):
    """[(C name, value)] of `enum name` in include/miyov/<header>.h."""
    with open(os.path.join(ROOT, "include", "miyov", header + ".h"), encoding="utf-8") as f:
        text = re.sub(r"/\*.*?\*/", "", f.read(), flags=re.S)
    body = re.search(r"\benum " + name + r" \{(.*?)\}", text, re.S)
    if body is None:
        raise SystemExit(f"enum {name} is not in {header}.h")
    out, following = [], 0
    for item in body[1].split(","):
        item = item.strip()
        if not item:
            continue
        m = re.fullmatch(r"(MV_\w+)(?:\s*=\s*(.+))?", item, re.S)
        if m is None:
            raise SystemExit(f"enum {name}: cannot read {item!r}")
        if m[2] is None:
            value = following
        else:
            expr = re.sub(r"\b(0x[0-9A-Fa-f]+|\d+)[uU]\b", r"\1", m[2].strip())
            if not re.fullmatch(r"[\s\dxA-Fa-f<()|-]+", expr):
                raise SystemExit(f"enum {name}: cannot read the value {m[2]!r}")
            value = eval(expr)  # noqa: S307 - only digits, <<, | and brackets get here
        out.append((m[1], value))
        following = value + 1
    return out


def generate():
    lines = [
        "# SPDX-License-Identifier: Apache-2.0",
        "# Copyright (c) 2026 The MiyovUI Authors",
        "# Generated by tools/gen_python_enums.py from include/miyov/*.h. Do not edit.",
        '"""The C API\'s enums as Python enums."""',
        "",
        "from enum import IntEnum, IntFlag",
    ]
    for cls, header, name, prefix, flags, doc in ENUMS:
        lines += ["", "", f"class {cls}({'IntFlag' if flags else 'IntEnum'}):", f'    """{doc}"""', ""]
        for c_name, value in enum_values(header, name):
            if not c_name.startswith(prefix):
                raise SystemExit(f"enum {name}: {c_name} does not start with {prefix}")
            member = c_name[len(prefix):]
            if member[0].isdigit():
                member = "D" + member
            lines.append(f"    {member} = {value}")
    return "\n".join(lines) + "\n"


def main():
    text = generate()
    if "--check" in sys.argv[1:]:
        with open(OUT, encoding="utf-8") as f:
            if f.read() != text:
                print("bindings/python/miyov/_enums.py is out of date: run python tools/gen_python_enums.py")
                return 1
        return 0
    with open(OUT, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    print(f"{OUT}: {len(ENUMS)} enums")
    return 0


if __name__ == "__main__":
    sys.exit(main())
