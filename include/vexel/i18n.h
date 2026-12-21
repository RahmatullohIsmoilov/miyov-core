/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright (c) 2026 The VexelUI Authors
 *
 * vexel/i18n.h -- localization (part of vexel-ui): translated strings with
 * plural forms, CLDR plural rules, and locale-aware numbers and dates.
 *
 * Locales are BCP 47 tags ("en", "en-GB", "de", "pt-BR", "uz-Latn",
 * "zh-Hans"); "_" and POSIX suffixes are accepted ("de_DE.UTF-8").
 * NULL or "" means the process locale: GetUserDefaultLocaleName on
 * Windows, LC_ALL / LC_MESSAGES / LANG on Linux ("C" and "POSIX" read as
 * "en"). Unknown regions fall back to the language ("fr-CA" -> "fr"),
 * unknown languages to "en".
 *
 * Built-in CLDR 46 data (number symbols, month and weekday names, date and
 * time patterns, first day of the week, cardinal plural rules) covers:
 * ar, cs, da, de, el, en, en-GB, es, fa, fi, fr, he, hi, hu, id, it, ja,
 * kk, ko, nb, nl, pl, pt, pt-PT, ro, ru, sv, th, tr, uk, uz, vi, zh,
 * zh-Hant. See tools/gen_cldr_data.py and third_party/cldr/LICENSE.
 *
 * Translations are per app (vx_app_set_locale picks the language) and come
 * from gettext .po catalogs or vx_app_add_translation. Widgets whose text
 * was set with vx_widget_set_text_key re-translate when the locale
 * changes; calendars and date pickers follow the app's locale.
 */
#ifndef VEXEL_I18N_H
#define VEXEL_I18N_H

#include "vexel/base.h"

#if defined(VX_STATIC)
#  define VX_I18N_API
#elif defined(VX_BUILDING_UI)
#  define VX_I18N_API VX_DLL_EXPORT
#else
#  define VX_I18N_API VX_DLL_IMPORT
#endif

struct vx_app;
struct vx_widget;

/* CLDR plural categories. */
enum vx_plural_category {
    VX_PLURAL_ZERO = 0,
    VX_PLURAL_ONE = 1,
    VX_PLURAL_TWO = 2,
    VX_PLURAL_FEW = 3,
    VX_PLURAL_MANY = 4,
    VX_PLURAL_OTHER = 5
};

/* Date and time lengths, as in CLDR (en: 12/21/26, Dec 21, 2026,
 * December 21, 2026, Monday, December 21, 2026). */
enum vx_date_style {
    VX_DATE_SHORT = 0,
    VX_DATE_MEDIUM = 1,
    VX_DATE_LONG = 2,
    VX_DATE_FULL = 3
};

/* Month and weekday name widths. */
enum vx_name_width {
    VX_NAME_WIDE = 0,        /* "January", "Monday" */
    VX_NAME_ABBREVIATED = 1, /* "Jan", "Mon" */
    VX_NAME_NARROW = 2,      /* "J", "M" */
    VX_NAME_SHORT = 3        /* weekdays only: "Mo" (months: as ABBREVIATED) */
};

enum vx_number_flags {
    VX_NUMBER_NO_GROUPING = 1U << 0 /* "12345.5" instead of "12,345.5" */
};

VX_EXTERN_C_BEGIN

/* ---- locales ------------------------------------------------------------- */

/* Canonical tag of the best built-in locale for `locale` ("de_AT.UTF-8" ->
 * "de"), snprintf style. */
VX_I18N_API size_t vx_locale_resolve(const char *locale, char *buffer, size_t buffer_size);
/* The process locale as a BCP 47 tag ("en-US"), snprintf style. */
VX_I18N_API size_t vx_locale_system(char *buffer, size_t buffer_size);
VX_I18N_API bool vx_locale_is_rtl(const char *locale);
/* 0 = Monday ... 6 = Sunday. */
VX_I18N_API uint32_t vx_locale_first_weekday(const char *locale);
/* Names in the locale's language: month 1-12, weekday 0 = Monday. */
VX_I18N_API size_t vx_locale_month_name(const char *locale, uint32_t month, uint32_t width, char *buffer,
                                        size_t buffer_size);
VX_I18N_API size_t vx_locale_weekday_name(const char *locale, uint32_t weekday, uint32_t width, char *buffer,
                                          size_t buffer_size);

/* ---- plural rules ---------------------------------------------------------- */

/* The CLDR cardinal category of `n` (e.g. ru: 1 ONE, 3 FEW, 5 MANY, 1.5
 * OTHER). Fractions count their visible digits: pass the number as shown. */
VX_I18N_API uint32_t vx_locale_plural_category(const char *locale, double n);

/* ---- numbers and dates ----------------------------------------------------------- */

/* `value` with the locale's decimal separator, grouping and digits (en
 * "1,234.5", de "1.234,5", fr "1 234,5", fa "۱٬۲۳۴٫۵"). `decimals` < 0
 * shows up to 3 decimals without trailing zeros, otherwise exactly that
 * many (rounded half away from zero). */
VX_I18N_API size_t vx_format_number(const char *locale, double value, int32_t decimals, uint32_t flags,
                                    char *buffer, size_t buffer_size);
/* `fraction` 0.25 -> "25%" (de "25 %", tr "%25"). */
VX_I18N_API size_t vx_format_percent(const char *locale, double fraction, int32_t decimals, char *buffer,
                                     size_t buffer_size);
/* An amount in an ISO 4217 currency ("USD", "EUR", "UZS", ...) with the
 * locale's currency pattern: en "$1,234.50", de "1.234,50 €". Currencies
 * without a symbol in the locale show their code. `decimals` < 0 = the
 * currency's usual digits (CLDR: 2 for most, 0 for JPY and KRW). */
VX_I18N_API size_t vx_format_currency(const char *locale, double amount, const char *currency_code,
                                      int32_t decimals, char *buffer, size_t buffer_size);
/* Parse a number written the locale's way ("1.234,5" in de); grouping is
 * optional. False if `text` is not a number. */
VX_I18N_API bool vx_parse_number(const char *locale, const char *text_utf8, double *out_value);

/* A date given as days since 1970-01-01 (proleptic Gregorian). */
VX_I18N_API size_t vx_format_date(const char *locale, int64_t days, uint32_t style, char *buffer,
                                  size_t buffer_size);
/* A time of day in seconds since midnight; `with_seconds` picks the
 * medium pattern ("3:04:05 PM") over the short one ("3:04 PM"). The
 * locale decides 12 or 24 hours. */
VX_I18N_API size_t vx_format_time(const char *locale, uint32_t seconds_of_day, bool with_seconds, char *buffer,
                                  size_t buffer_size);

/* ---- translations ------------------------------------------------------------------ */

/* The app's language for translations and widget formatting. NULL or ""
 * returns to the process locale. Re-translates widgets set with
 * vx_widget_set_text_key and relabels calendars and date pickers. */
VX_I18N_API vx_result vx_app_set_locale(struct vx_app *app, const char *locale);
/* The resolved tag in effect ("de"), valid until the next set_locale. */
VX_I18N_API const char *vx_app_get_locale(const struct vx_app *app);

/* Load a gettext .po catalog for `locale` (merged into what is loaded):
 * msgctxt, msgid, msgid_plural, msgstr[n] and the Plural-Forms header,
 * whose expression is evaluated (otherwise the locale's CLDR rule picks
 * the form). Fuzzy entries are skipped. VX_ERROR_INVALID_ARGUMENT names
 * the first bad line through `out_error_line` (optional). */
VX_I18N_API vx_result vx_app_load_po_file(struct vx_app *app, const char *locale, const char *path_utf8,
                                          uint32_t *out_error_line);
VX_I18N_API vx_result vx_app_load_po_data(struct vx_app *app, const char *locale, const char *data,
                                          size_t length, uint32_t *out_error_line);
/* Add one translation. `context` may be NULL. For plurals, `forms` holds
 * one string per plural form of the catalog's Plural-Forms or, without
 * one, per CLDR category in vx_plural_category order (only those the
 * locale uses), separated by '\0' and ended by an empty string. */
VX_I18N_API vx_result vx_app_add_translation(struct vx_app *app, const char *locale, const char *context,
                                             const char *msgid, const char *msgstr);
VX_I18N_API vx_result vx_app_add_plural_translation(struct vx_app *app, const char *locale, const char *context,
                                                    const char *msgid, const char *msgid_plural,
                                                    const char *forms);
/* Forget every catalog. */
VX_I18N_API void vx_app_clear_translations(struct vx_app *app);

/* The translation of `msgid` in the app's locale, or `msgid` itself,
 * snprintf style. `context` may be NULL. */
VX_I18N_API size_t vx_translate(const struct vx_app *app, const char *context, const char *msgid, char *buffer,
                                size_t buffer_size);
/* The plural form for `n`, with every "{n}" replaced by `n` in the
 * locale's number format: "{n} files" -> "1 Datei" / "3 Dateien". Without
 * a translation: msgid when the English rule says ONE, else msgid_plural. */
VX_I18N_API size_t vx_translate_plural(const struct vx_app *app, const char *context, const char *msgid,
                                       const char *msgid_plural, double n, char *buffer, size_t buffer_size);
/* Convenience for C: the translation as a pointer that stays valid until
 * the catalogs or the locale change (msgid itself when untranslated). */
VX_I18N_API const char *vx_tr(const struct vx_app *app, const char *msgid);

/* Set a widget's text from a message id: it shows the translation and
 * follows locale changes (vx_widget_set_text ends that). */
VX_I18N_API vx_result vx_widget_set_text_key(struct vx_widget *widget, const char *context, const char *msgid);

VX_EXTERN_C_END

#endif /* VEXEL_I18N_H */
