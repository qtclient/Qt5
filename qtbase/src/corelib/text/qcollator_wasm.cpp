// Copyright (C) 2026 qtclient contributors
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

// QCollator on WebAssembly: the browser's Intl.Collator.
//
// The wasm build has no ICU, and the POSIX back-end compares in the C library's
// C locale only: it warned for every collator that was not the system locale's
// and ignored case insensitivity, numeric mode and punctuation. Every browser
// ships Intl.Collator, which takes the locale and all three options.

#include "qcollator_p.h"
#include "qstringlist.h"
#include "qstring.h"
#include "qhash.h"

#include <emscripten/val.h>

QT_BEGIN_NAMESPACE

namespace {

// Intl objects belong to the calling thread's JavaScript realm (each pthread is
// a Worker), so every thread keeps its own collators, one per option set.
emscripten::val intlCollator(const QString &options)
{
    thread_local QHash<QString, emscripten::val> collators;
    const auto it = collators.constFind(options);
    if (it != collators.constEnd())
        return it.value();

    // options = "<bcp47>|<sensitivity>|<numeric>|<ignorePunctuation>"
    const QStringList parts = options.split(u'|');
    emscripten::val init = emscripten::val::object();
    init.set("usage", std::string("sort"));
    init.set("sensitivity", parts.value(1).toStdString());
    init.set("numeric", parts.value(2) == u"1");
    init.set("ignorePunctuation", parts.value(3) == u"1");
    emscripten::val intl = emscripten::val::global("Intl")["Collator"];
    emscripten::val locales = emscripten::val::array();
    locales.call<void>("push", parts.value(0).toEcmaString());
    // supportedLocalesOf instead of a throwing constructor: an unknown tag
    // falls back to the browser's default locale.
    emscripten::val supported = intl.call<emscripten::val>("supportedLocalesOf", locales);
    emscripten::val collator = intl.new_(supported, init);
    collators.insert(options, collator);
    return collator;
}

int intlCompare(const QString &options, QStringView s1, QStringView s2)
{
    const int result = intlCollator(options).call<int>(
            "compare", s1.toString().toEcmaString(), s2.toString().toEcmaString());
    return result < 0 ? -1 : result > 0 ? 1 : 0;
}

} // namespace

void QCollatorPrivate::init()
{
    // Case-insensitive: "accent" still tells "a" from "á" but not from "A".
    const char *sensitivity = caseSensitivity == Qt::CaseSensitive ? "variant" : "accent";
    wasmOptions = locale.bcp47Name() + u'|' + QLatin1StringView(sensitivity) + u'|'
            + (numericMode ? u'1' : u'0') + u'|' + (ignorePunctuation ? u'1' : u'0');
    collator = true;
    dirty = false;
}

void QCollatorPrivate::cleanup()
{
}

int QCollator::compare(QStringView s1, QStringView s2) const
{
    if (!s1.size())
        return s2.size() ? -1 : 0;
    if (!s2.size())
        return +1;

    if (d->isC())
        return s1.compare(s2, caseSensitivity());

    d->ensureInitialized();
    return intlCompare(d->wasmOptions, s1, s2);
}

QCollatorSortKey QCollator::sortKey(const QString &string) const
{
    d->ensureInitialized();
    // Intl.Collator has no sort keys: keep the string with the options and
    // compare through the same collator.
    return QCollatorSortKey(new QCollatorSortKeyPrivate(
            QStringList{ d->isC() ? QString() : d->wasmOptions, string }));
}

int QCollatorSortKey::compare(const QCollatorSortKey &otherKey) const
{
    const QStringList &a = d->m_key;
    const QStringList &b = otherKey.d->m_key;
    if (a.at(0).isEmpty())
        return a.at(1).compare(b.at(1));
    return intlCompare(a.at(0), a.at(1), b.at(1));
}

QT_END_NAMESPACE
