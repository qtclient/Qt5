// Copyright (C) 2019 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only
// Qt-Security score:significant reason:default

#include "qwasminputcontext.h"
#include "qwasmwindow.h"

#include <QRectF>
#include <QLoggingCategory>
#include <qguiapplication.h>
#include <qwindow.h>
#include <qpa/qplatforminputcontext.h>
#include <qpa/qwindowsysteminterface.h>
#if QT_CONFIG(clipboard)
#include <QClipboard>
#endif
#include <QtGui/qtextobject.h>
#include <QtGui/qinputmethod.h>
#include <QtCore/qtimer.h>
#include <QtCore/qmetaobject.h>

#include <algorithm>
#include <optional>

#include <emscripten.h>

// Mobile keyboard policy, opening half (QWasmWindow::trackKeyboardTap closes
// it): the virtual keyboard opens when the user taps the focused text field,
// never because a text item merely holds Qt focus. iOS Safari raises the
// keyboard only for focus() on the stack of a user gesture's event, and Qt's
// C++ handlers run after the browser dispatched the event (JSPI), so these
// listeners focus the IME input element while the browser dispatches it.
// QWasmInputContext marks the element data-qt-text-field and sizes it to the
// focused field (invisible, below the canvas); a tap inside it focuses it:
//  - on the press, when the field already had Qt focus;
//  - on the release, when Qt has handled the press by then;
//  - on the tap's click, otherwise: the browser dispatches it once Qt has
//    handled the release, the event a Qt Quick text field takes focus on.
EM_JS_DEPS(qwasminputcontext_keyboard_gesture, "$Emval");
EM_JS(void, qt_wasm_install_keyboard_gesture, (emscripten::EM_VAL windowElement), {
    const win = Emval.toValue(windowElement);
    if (!win || win.qtKeyboardGesture)
        return;
    win.qtKeyboardGesture = true;
    const slop = 8; // around the field
    const tapDistance = 10; // a release further away ends a drag
    let press = null;
    let tap = false;
    const openKeyboard = (x, y) => {
        try {
            const input = win.querySelector(":scope > .qt-window-input-element");
            if (!input || !input.hasAttribute("data-qt-text-field"))
                return;
            const r = input.getBoundingClientRect();
            if (!(r.width > 1 && x >= r.left - slop && x <= r.right + slop
                  && y >= r.top - slop && y <= r.bottom + slop))
                return;
            const root = input.getRootNode();
            const focused = root && root.activeElement === input;
            if (focused && input.qtKeyboardShown)
                return;
            // Focused without a gesture (before the first touch, or after a
            // keyboard dismissal) raises no keyboard on iOS: blur and focus
            // again inside this one.
            if (focused)
                input.blur();
            input.focus({ preventScroll: true });
            if (!input.qtKeyboardListener) {
                input.qtKeyboardListener = true;
                input.addEventListener("blur", () => { input.qtKeyboardShown = false; });
            }
            input.qtKeyboardShown = true;
        } catch (e) {
        }
    };
    win.addEventListener("pointerdown", (event) => {
        tap = false;
        press = (event.pointerType === "touch" || event.pointerType === "pen") && event.isPrimary
                ? { id: event.pointerId, x: event.clientX, y: event.clientY }
                : null;
        if (press)
            openKeyboard(press.x, press.y);
    }, true);
    win.addEventListener("pointerup", (event) => {
        if (!press || event.pointerId !== press.id)
            return;
        tap = Math.abs(event.clientX - press.x) <= tapDistance
                && Math.abs(event.clientY - press.y) <= tapDistance;
        if (tap)
            openKeyboard(press.x, press.y);
    }, true);
    win.addEventListener("pointercancel", () => { press = null; tap = false; }, true);
    win.addEventListener("click", () => {
        if (tap)
            openKeyboard(press.x, press.y);
        tap = false;
    }, true);
});

QT_BEGIN_NAMESPACE

Q_LOGGING_CATEGORY(qLcQpaWasmInputContext, "qt.qpa.wasm.inputcontext")

using namespace qstdweb;

void QWasmInputContext::inputCallback(emscripten::val event)
{
    emscripten::val inputType = event["inputType"];
    if (inputType.isNull() || inputType.isUndefined())
        return;
    const auto inputTypeString = inputType.as<std::string>();

    // also may be dataTransfer
    // containing rich text
    emscripten::val inputData = event["data"];
    QString inputStr = (!inputData.isNull() && !inputData.isUndefined())
        ? QString::fromEcmaString(inputData) : QString();

    // There are many inputTypes for InputEvent
    // https://www.w3.org/TR/input-events-1/
    // Some of them should be implemented here later.
    qCDebug(qLcQpaWasmInputContext) << Q_FUNC_INFO << "inputType : " << inputTypeString;
    if (!inputTypeString.compare("deleteContentBackward")) {

        QInputMethodQueryEvent queryEvent(Qt::ImQueryAll);
        QCoreApplication::sendEvent(m_focusObject, &queryEvent);
        int cursorPosition = queryEvent.value(Qt::ImCursorPosition).toInt();
        int deleteLength = rangesPair.second - rangesPair.first;
        int deleteFrom = -1;

        if (cursorPosition >= rangesPair.first) {
            deleteFrom = -(cursorPosition - rangesPair.first);
        }
        QInputMethodEvent e;
        e.setCommitString(QString(), deleteFrom, deleteLength);
        QCoreApplication::sendEvent(m_focusObject, &e);

        rangesPair.first = 0;
        rangesPair.second = 0;

        event.call<void>("stopImmediatePropagation");
        return;
    } else if (!inputTypeString.compare("deleteContentForward")) {
        QWindowSystemInterface::handleKeyEvent(0, QEvent::KeyPress, Qt::Key_Delete, Qt::NoModifier);
        QWindowSystemInterface::handleKeyEvent(0, QEvent::KeyRelease, Qt::Key_Delete, Qt::NoModifier);
        event.call<void>("stopImmediatePropagation");
        return;
    } else if (!inputTypeString.compare("insertCompositionText")) {
        qCDebug(qLcQpaWasmInputContext) << "insertCompositionText : " << inputStr;
        event.call<void>("stopImmediatePropagation");

        QInputMethodQueryEvent queryEvent(Qt::ImQueryAll);
        QCoreApplication::sendEvent(m_focusObject, &queryEvent);

        int qCursorPosition = queryEvent.value(Qt::ImCursorPosition).toInt() ;
        int replaceIndex = (qCursorPosition - rangesPair.first);
        int replaceLength = rangesPair.second  - rangesPair.first;

        setPreeditString(inputStr, replaceIndex);
        insertPreedit(replaceLength);

        rangesPair.first = 0;
        rangesPair.second = 0;
        event.call<void>("stopImmediatePropagation");
        return;
    } else if (!inputTypeString.compare("insertReplacementText")) {
        // the previous input string up to the space, needs replaced with this
        // used on iOS when continuing composition after focus change
        // there's no range given

        qCDebug(qLcQpaWasmInputContext) << "insertReplacementText >>>>" << "inputString : " << inputStr;
        emscripten::val ranges = event.call<emscripten::val>("getTargetRanges");

        m_preeditString.clear();
        std::string elementString = m_inputElement["value"].as<std::string>();
        QInputMethodQueryEvent queryEvent(Qt::ImQueryAll);
        QCoreApplication::sendEvent(m_focusObject, &queryEvent);
        QString textFieldString = queryEvent.value(Qt::ImTextBeforeCursor).toString();
        int qCursorPosition = queryEvent.value(Qt::ImCursorPosition).toInt();

        if (rangesPair.first != 0 || rangesPair.second != 0) {

            int replaceIndex = (qCursorPosition - rangesPair.first);
            int replaceLength = rangesPair.second  - rangesPair.first;
            replaceText(inputStr, -replaceIndex, replaceLength);
            rangesPair.first = 0;
            rangesPair.second = 0;

        } else {
            int spaceIndex = textFieldString.lastIndexOf(' ') + 1;
            int replaceIndex = (qCursorPosition - spaceIndex);

            replaceText(inputStr, -replaceIndex, replaceIndex);
        }

        event.call<void>("stopImmediatePropagation");

        return;
    } else if (!inputTypeString.compare("deleteCompositionText")) {
        setPreeditString("", 0);
        insertPreedit();
        event.call<void>("stopImmediatePropagation");
        return;
    } else if (!inputTypeString.compare("insertFromComposition")) {
        setPreeditString(inputStr, 0);
        insertPreedit();
        event.call<void>("stopImmediatePropagation");
        return;
    } else if (!inputTypeString.compare("insertText")) {
        if ((rangesPair.first != 0 || rangesPair.second != 0)
            && rangesPair.first != rangesPair.second) {

            QInputMethodQueryEvent queryEvent(Qt::ImQueryAll);
            QCoreApplication::sendEvent(m_focusObject, &queryEvent);

            int qCursorPosition = queryEvent.value(Qt::ImCursorPosition).toInt();
            int replaceIndex = (qCursorPosition - rangesPair.first);
            int replaceLength = rangesPair.second  - rangesPair.first;

            replaceText(inputStr, -replaceIndex, replaceLength);

            rangesPair.first = 0;
            rangesPair.second = 0;

        } else {
            insertText(inputStr);
         }

        event.call<void>("stopImmediatePropagation");
#if QT_CONFIG(clipboard)
    } else if (!inputTypeString.compare("insertFromPaste")) {
        insertText(QGuiApplication::clipboard()->text());
        event.call<void>("stopImmediatePropagation");
    // These can be supported here,
    // But now, keyCallback in QWasmWindow
    // will take them as exceptions.
    //} else if (!inputTypeString.compare("deleteByCut")) {
#endif
    } else {
        qCWarning(qLcQpaWasmInputContext) << Q_FUNC_INFO << "inputType \"" <<
            inputType.as<std::string>() << "\" is not supported in Qt yet";
    }
}

void QWasmInputContext::compositionEndCallback(emscripten::val event)
{
    const auto inputStr = QString::fromEcmaString(event["data"]);

    if (preeditString().isEmpty()) // we get final results from inputCallback
        return;

    if (inputStr != preeditString()) {
        qCWarning(qLcQpaWasmInputContext) << Q_FUNC_INFO
                    << "Composition string" << inputStr
                    << "is differ from" << preeditString();
    }
    commitPreeditAndClear();
}

void QWasmInputContext::compositionStartCallback(emscripten::val event)
{
     Q_UNUSED(event);

    // Do nothing when starting composition
}

void QWasmInputContext::compositionUpdateCallback(emscripten::val event)
{
    const auto compositionStr = QString::fromEcmaString(event["data"]);
    qCDebug(qLcQpaWasmInputContext) << Q_FUNC_INFO << compositionStr;

    setPreeditString(compositionStr, 0);
}

void QWasmInputContext::beforeInputCallback(emscripten::val event)
{
    emscripten::val ranges = event.call<emscripten::val>("getTargetRanges");

    auto length = ranges["length"].as<int>();
    for (auto i = 0; i < length; i++) {
        emscripten::val range = ranges[i];
        qCDebug(qLcQpaWasmInputContext) << "startOffset" << range["startOffset"].as<int>();
        qCDebug(qLcQpaWasmInputContext) << "endOffset" << range["endOffset"].as<int>();
        rangesPair.first = range["startOffset"].as<int>();
        rangesPair.second = range["endOffset"].as<int>();
    }
}

QWasmInputContext::QWasmInputContext()
{
    qCDebug(qLcQpaWasmInputContext) << Q_FUNC_INFO;
}

QWasmInputContext::~QWasmInputContext()
{
}

void QWasmInputContext::update(Qt::InputMethodQueries queries)
{
    qCDebug(qLcQpaWasmInputContext) << Q_FUNC_INFO << queries;

    if ((queries & Qt::ImEnabled) && (inputMethodAccepted() != m_inputMethodAccepted)) {
        if (m_focusObject && !m_preeditString.isEmpty())
            commitPreeditAndClear();
        updateInputElement();
    }
    // The IME input element covers the focused field: the touch gesture
    // handler opens the keyboard for presses inside it, so it must follow
    // the field (cursor moves, layout changes) and not only focus changes.
    if (queries & (Qt::ImCursorRectangle | Qt::ImAnchorRectangle | Qt::ImInputItemClipRectangle))
        updateGeometry();
    QPlatformInputContext::update(queries);
}

void QWasmInputContext::showInputPanel()
{
    qCDebug(qLcQpaWasmInputContext) << Q_FUNC_INFO;

    // Note: showInputPanel not necessarily called, we shall
    // still accept input if we have a focus object and
    // inputMethodAccepted().
    updateInputElement();
}

void QWasmInputContext::updateGeometry()
{
    if (m_inputElement.isNull())
        return;

    const QWindow *focusWindow = QGuiApplication::focusWindow();
    if (!m_focusObject || !focusWindow || !m_inputMethodAccepted) {
        // Parked at the corner; no field rectangle is ever this one.
        const QRect parked(0, 0, -1, -1);
        if (m_inputElementRect == parked)
            return;
        m_inputElementRect = parked;
        m_inputElement["style"].set("left", "0px");
        m_inputElement["style"].set("top", "0px");
    } else {
        Q_ASSERT(focusWindow);
        Q_ASSERT(m_focusObject);
        Q_ASSERT(m_inputMethodAccepted);

        const QRect inputItemRectangle = QPlatformInputContext::inputItemRectangle().toRect();
        // Typing moves the cursor, not the field: no DOM writes (each one can
        // make iOS re-scroll the focused input into view).
        if (m_inputElementRect == inputItemRectangle)
            return;
        m_inputElementRect = inputItemRectangle;
        qCDebug(qLcQpaWasmInputContext) << Q_FUNC_INFO << "propagating inputItemRectangle:" << inputItemRectangle;
        m_inputElement["style"].set("left", std::to_string(inputItemRectangle.x()) + "px");
        m_inputElement["style"].set("top", std::to_string(inputItemRectangle.y()) + "px");
        // The element covers the field (still invisible and below the canvas):
        // the keyboard gesture listeners (qt_wasm_install_keyboard_gesture) open the
        // virtual keyboard for taps inside this rectangle only.
        m_inputElement["style"].set("width", std::to_string(std::max(1, inputItemRectangle.width())) + "px");
        m_inputElement["style"].set("height", std::to_string(std::max(1, inputItemRectangle.height())) + "px");
    }
}

bool QWasmInputContext::inputElementHasFocus() const
{
    if (m_inputElement.isNull())
        return false;
    emscripten::val root = m_inputElement.call<emscripten::val>("getRootNode");
    if (root.isNull() || root.isUndefined())
        return false;
    emscripten::val active = root["activeElement"];
    return !active.isNull() && !active.isUndefined() && active.strictlyEquals(m_inputElement);
}

namespace {

bool acceptsTextInput(QObject *object)
{
    if (!object)
        return false;
    const QVariant visible = object->property("visible");
    const QVariant enabled = object->property("enabled");
    if ((visible.isValid() && !visible.toBool()) || (enabled.isValid() && !enabled.toBool()))
        return false;
    QInputMethodQueryEvent query(Qt::ImEnabled | Qt::ImReadOnly);
    QCoreApplication::sendEvent(object, &query);
    return query.value(Qt::ImEnabled).toBool() && !query.value(Qt::ImReadOnly).toBool();
}

// QQuickItem's invokables, reached through the meta-object (no QtQuick link).
QObject *nextInFocusChain(QObject *item)
{
    const QMetaObject *mo = item->metaObject();
    const int index = mo->indexOfMethod("nextItemInFocusChain(bool)");
    if (index < 0)
        return nullptr;
    // Returns a QQuickItem*: a QObject pointer of the same layout. Called
    // through qt_metacall: QMetaMethod::invoke's variadic overload takes a plain
    // QMetaMethodReturnArgument for the first argument, fails, and warns on
    // every call ("cannot convert formal parameter 0").
    QObject *next = nullptr;
    bool forward = true;
    void *args[] = { &next, &forward };
    QMetaObject::metacall(item, QMetaObject::InvokeMetaMethod, index, args);
    return next;
}

std::optional<QPointF> scenePosition(QObject *item)
{
    QPointF position;
    if (!QMetaObject::invokeMethod(item, "mapToGlobal", Qt::DirectConnection, qReturnArg(position),
                                   QPointF(0, 0)))
        return std::nullopt;
    return position;
}

} // namespace

QObject *QWasmInputContext::nextTextItem() const
{
    if (!m_focusObject)
        return nullptr;
    const std::optional<QPointF> from = scenePosition(m_focusObject);
    if (!from)
        return nullptr;
    QObject *item = m_focusObject;
    for (int step = 0; step < 32; ++step) {
        item = nextInFocusChain(item);
        if (!item || item == m_focusObject)
            return nullptr;
        if (!acceptsTextInput(item))
            continue;
        // Only forward (reading order): the chain wraps from the last field
        // back to the first, and that one's Enter must submit.
        const std::optional<QPointF> to = scenePosition(item);
        if (!to)
            return nullptr;
        const bool below = to->y() > from->y() + 2;
        const bool rightOnRow = qAbs(to->y() - from->y()) <= 2 && to->x() > from->x();
        return (below || rightOnRow) ? item : nullptr;
    }
    return nullptr;
}

std::string QWasmInputContext::enterKeyHint()
{
    m_enterNextItem = nullptr;
    QInputMethodQueryEvent query(Qt::ImEnterKeyType | Qt::ImHints);
    QCoreApplication::sendEvent(m_focusObject, &query);
    switch (static_cast<Qt::EnterKeyType>(query.value(Qt::ImEnterKeyType).toInt())) {
    case Qt::EnterKeyReturn: return "enter";
    case Qt::EnterKeyDone: return "done";
    case Qt::EnterKeyGo: return "go";
    case Qt::EnterKeySend: return "send";
    case Qt::EnterKeySearch: return "search";
    case Qt::EnterKeyNext: return "next";
    case Qt::EnterKeyPrevious: return "previous";
    case Qt::EnterKeyDefault: break;
    }
    // Default: like a form on a phone, "Next" while a text field follows in
    // the tab chain (touch input moves there on Enter), else "Go" for a
    // password (the form's submit) and the plain return key otherwise.
    if (QObject *next = nextTextItem()) {
        m_enterNextItem = next;
        return "next";
    }
    if (Qt::InputMethodHints(query.value(Qt::ImHints).toInt()).testFlag(Qt::ImhHiddenText))
        return "go";
    return {};
}

bool QWasmInputContext::moveFocusOnEnter()
{
    if (!m_touchInput || !m_enterNextItem || !isActive())
        return false;
    QObject *next = m_enterNextItem;
    m_enterNextItem = nullptr;
    if (!acceptsTextInput(next))
        return false;
    // The keyboard stays up: updateInputElement keeps the focused element.
    return QMetaObject::invokeMethod(next, "forceActiveFocus", Qt::DirectConnection);
}

bool QWasmInputContext::focusedFieldContains(const QPointF &windowPoint) const
{
    if (!m_focusObject || !m_inputMethodAccepted)
        return false;
    // The rectangle the IME input element covers (updateGeometry), with the
    // slop the keyboard gesture listeners allow around it.
    const QRectF field = QPlatformInputContext::inputItemRectangle();
    return field.isValid() && field.adjusted(-8, -8, 8, 8).contains(windowPoint);
}

void QWasmInputContext::installKeyboardGesture(emscripten::val windowElement)
{
    qt_wasm_install_keyboard_gesture(windowElement.as_handle());
}

void QWasmInputContext::dismissKeyboard()
{
    if (!inputElementHasFocus())
        return;
    qCDebug(qLcQpaWasmInputContext) << Q_FUNC_INFO;
    if (QWasmWindow *focusWindow = QWasmWindow::fromWindow(QGuiApplication::focusWindow()))
        focusWindow->focus();
    else
        m_inputElement.call<void>("blur");
}

void QWasmInputContext::updateInputElement()
{
    // Focusing the input element or the window's focus helper fires DOM focus
    // events synchronously; their handlers can move Qt focus and land here
    // again. Run once more after the outer pass instead of nesting (iOS Safari
    // looped here hundreds of times a second until the tab was killed).
    if (m_updatingInputElement) {
        m_inputElementUpdatePending = true;
        return;
    }
    m_updatingInputElement = true;
    for (int pass = 0; pass < 2; ++pass) {
        m_inputElementUpdatePending = false;
        updateInputElementNow();
        if (!m_inputElementUpdatePending)
            break;
    }
    m_updatingInputElement = false;
}

void QWasmInputContext::updateInputElementNow()
{
    m_inputMethodAccepted = inputMethodAccepted();

    // Mobile devices can dismiss keyboard/IME and focus is still on input.
    // Successive clicks on the same input should open the keyboard/IME.
    updateGeometry();

    // If there is no focus object, or no visible input panel, remove focus
    QWasmWindow *focusWindow = QWasmWindow::fromWindow(QGuiApplication::focusWindow());
    if (!m_focusObject || !focusWindow || !m_inputMethodAccepted) {
        // Focus moving from one text field to another can pass through an
        // item that takes no text (Qt Quick clears the old scope's focus
        // before it sets the new one). With the virtual keyboard up, tearing
        // the input down here closes the keyboard between two fields: decide
        // once those focus changes are done, on the next event loop pass.
        // Every update until then waits too (one focus change can bring
        // several: the focus object, ImEnabled, the input panel).
        if (inputElementHasFocus() && !m_teardownNow) {
            if (!m_teardownPending) {
                m_teardownPending = true;
                QTimer::singleShot(0, this, [this] {
                    m_teardownPending = false;
                    m_teardownNow = true;
                    updateInputElement();
                    m_teardownNow = false;
                });
            }
            return;
        }
        if (!m_inputElement.isNull()) {
            m_inputElement.set("value", "");
            m_inputElement.set("inputMode", std::string("none"));
            m_inputElement.call<void>("removeAttribute", std::string("data-qt-text-field"));
            m_inputElement.call<void>("removeAttribute", std::string("enterkeyhint"));
        }
        m_enterNextItem = nullptr;

        qCDebug(qLcQpaWasmInputContext) << Q_FUNC_INFO << "tearing down the input";
        if (focusWindow) {
            focusWindow->focus();
        } else {
            if (!m_inputElement.isNull())
                m_inputElement.call<void>("blur");
        }

        m_inputElement = emscripten::val::null();
        m_inputElementRect.reset();
        return;
    }

    Q_ASSERT(focusWindow);
    Q_ASSERT(m_focusObject);
    Q_ASSERT(m_inputMethodAccepted);

    emscripten::val inputElement = focusWindow->inputElement();
    if (!inputElement.strictlyEquals(m_inputElement)) {
        m_inputElement = inputElement;
        m_inputElementRect.reset();
        updateGeometry();
    }

    qCDebug(qLcQpaWasmInputContext) << Q_FUNC_INFO << QRectF::fromDOMRect(m_inputElement.call<emscripten::val>("getBoundingClientRect"));

    // Set the text input
    QInputMethodQueryEvent queryEvent(Qt::ImQueryAll);
    QCoreApplication::sendEvent(m_focusObject, &queryEvent);
    qCDebug(qLcQpaWasmInputContext) << "Qt surrounding text: " << queryEvent.value(Qt::ImSurroundingText).toString();
    qCDebug(qLcQpaWasmInputContext) << "Qt current selection: " << queryEvent.value(Qt::ImCurrentSelection).toString();
    qCDebug(qLcQpaWasmInputContext) << "Qt text before cursor: " << queryEvent.value(Qt::ImTextBeforeCursor).toString();
    qCDebug(qLcQpaWasmInputContext) << "Qt text after cursor: " << queryEvent.value(Qt::ImTextAfterCursor).toString();
    qCDebug(qLcQpaWasmInputContext) << "Qt cursor position: " << queryEvent.value(Qt::ImCursorPosition).toInt();
    qCDebug(qLcQpaWasmInputContext) << "Qt anchor position: " << queryEvent.value(Qt::ImAnchorPosition).toInt();

    m_inputElement.set("value", queryEvent.value(Qt::ImSurroundingText).toString().toStdString());

    m_inputElement.set("selectionStart", queryEvent.value(Qt::ImAnchorPosition).toUInt());
    m_inputElement.set("selectionEnd", queryEvent.value(Qt::ImCursorPosition).toUInt());

    QInputMethodQueryEvent query((Qt::InputMethodQueries(Qt::ImHints)));
    QCoreApplication::sendEvent(m_focusObject, &query);
    const Qt::InputMethodHints imHints = static_cast<Qt::InputMethodHints>(query.value(Qt::ImHints).toInt());
    const bool hidden = imHints.testFlag(Qt::ImhHiddenText);

    // Always type "text": iOS dismisses the keyboard when a focused <input>'s
    // type changes (Next from an e-mail to a password field), and a password
    // input invites Safari's AutoFill. The element is invisible; a hidden
    // field only needs the keyboard without suggestions or corrections.
    const std::string curType = m_inputElement["type"].isString()
            ? m_inputElement["type"].as<std::string>()
            : std::string();
    if (curType != "text")
        m_inputElement.set("type", std::string("text"));
    const bool literal = hidden || imHints.testFlag(Qt::ImhSensitiveData)
            || imHints.testFlag(Qt::ImhNoPredictiveText)
            || (imHints & (Qt::ImhEmailCharactersOnly | Qt::ImhUrlCharactersOnly));
    m_inputElement.call<void>("setAttribute", std::string("autocorrect"), std::string(literal ? "off" : "on"));
    m_inputElement.call<void>("setAttribute", std::string("autocapitalize"),
                              std::string(literal || imHints.testFlag(Qt::ImhNoAutoUppercase) ? "off" : "sentences"));
    m_inputElement.set("spellcheck", !literal);
    // iOS zooms the page into an input whose text is smaller than 16px.
    m_inputElement["style"].set("fontSize", std::string("16px"));

// change inputmode to suit Qt imhints

    std::string inMode = "text";

    if (imHints & Qt::ImhDigitsOnly)
        inMode = "numeric";
    if (imHints & Qt::ImhFormattedNumbersOnly)
        inMode = "decimal";
    if (imHints & Qt::ImhDialableCharactersOnly)
        inMode = "tel";
    if (imHints & Qt::ImhEmailCharactersOnly)
        inMode = "email";
    if (imHints & Qt::ImhUrlCharactersOnly)
        inMode = "url";
    // search ??
    m_inputElement.set("inputMode",inMode);

    const std::string hint = enterKeyHint();
    if (hint.empty())
        m_inputElement.call<void>("removeAttribute", std::string("enterkeyhint"));
    else
        m_inputElement.call<void>("setAttribute", std::string("enterkeyhint"), hint);
    m_inputElement.call<void>("setAttribute", std::string("data-qt-text-field"), std::string("1"));

    // Touch input behaves like a mobile platform: a text item taking Qt focus
    // (the game's chat line always has it) does not open the virtual
    // keyboard. The keyboard opens when the user taps the field — the gesture
    // handler focuses this element then — and stays while focus moves between
    // fields. Until then the window's focus helper keeps the key events, so a
    // hardware keyboard still types into the field.
    if (m_touchInput && !inputElementHasFocus()) {
        qCDebug(qLcQpaWasmInputContext) << Q_FUNC_INFO << "keyboard not up: keys go to the focus helper";
        focusWindow->focus();
        return;
    }
    emscripten::val options = emscripten::val::object();
    options.set("preventScroll", true);
    m_inputElement.call<void>("focus", options);
}

void QWasmInputContext::setFocusObject(QObject *object)
{
    qCDebug(qLcQpaWasmInputContext) << Q_FUNC_INFO << object << inputMethodAccepted();

    // Commit the previous composition before change m_focusObject
    if (m_focusObject && !m_preeditString.isEmpty())
        commitPreeditAndClear();

    m_focusObject = object;

    // The focus item also moves without an input method update (a dialog
    // being laid out or animated in, a list scrolling): QInputMethod only
    // signals its new transform.
    if (!m_followsInputItem) {
        m_followsInputItem = true;
        QInputMethod *inputMethod = QGuiApplication::inputMethod();
        connect(inputMethod, &QInputMethod::cursorRectangleChanged, this, [this] { updateGeometry(); });
        connect(inputMethod, &QInputMethod::inputItemClipRectangleChanged, this, [this] { updateGeometry(); });
    }

    updateInputElement();
    QPlatformInputContext::setFocusObject(object);
}

void QWasmInputContext::hideInputPanel()
{
    qCDebug(qLcQpaWasmInputContext) << Q_FUNC_INFO;

    // hide only if m_focusObject does not exist
    if (!m_focusObject)
        updateInputElement();
}

void QWasmInputContext::setPreeditString(QString preeditStr, int replaceSize)
{
    qCDebug(qLcQpaWasmInputContext) << Q_FUNC_INFO  << preeditStr << replaceSize;
    m_preeditString = preeditStr;
    m_replaceIndex = replaceSize;
}

void QWasmInputContext::insertPreedit(int replaceLength)
{
    qCDebug(qLcQpaWasmInputContext) << Q_FUNC_INFO << m_preeditString;
    if (replaceLength == 0)
        replaceLength = m_preeditString.length();

    QList<QInputMethodEvent::Attribute> attributes;
    {
        QInputMethodEvent::Attribute attr_cursor(QInputMethodEvent::Cursor,
                                                 0,
                                                 1);
        attributes.append(attr_cursor);

        QTextCharFormat format;
        format.setFontUnderline(true);
        format.setUnderlineStyle(QTextCharFormat::SingleUnderline);
        QInputMethodEvent::Attribute attr_format(QInputMethodEvent::TextFormat,
                                                0,
                                                replaceLength, format);
        attributes.append(attr_format);
    }

    QInputMethodEvent e(m_preeditString, attributes);
    if (m_replaceIndex > 0)
        e.setCommitString("", -m_replaceIndex, replaceLength);
    QCoreApplication::sendEvent(m_focusObject, &e);
}

void QWasmInputContext::commitPreeditAndClear()
{
    if (m_preeditString.isEmpty())
        return;
    QInputMethodEvent e;
    e.setCommitString(m_preeditString);
    m_preeditString.clear();
    QCoreApplication::sendEvent(m_focusObject, &e);
}

void QWasmInputContext::insertText(QString inputStr, bool replace)
{ // commitString
    qCDebug(qLcQpaWasmInputContext) << Q_FUNC_INFO << inputStr << replace;
    Q_UNUSED(replace);
    if (!inputStr.isEmpty()) {
        const int replaceLen = 0;
        QInputMethodEvent e;
        e.setCommitString(inputStr, -replaceLen, replaceLen);
        QCoreApplication::sendEvent(m_focusObject, &e);
    }
}

/* This will replace the text in the focusobject at replaceFrom position, and replaceSize length
 with the text in inputStr. */

 void QWasmInputContext::replaceText(QString inputStr, int replaceFrom, int replaceSize)
 {
    qCDebug(qLcQpaWasmInputContext) << Q_FUNC_INFO << inputStr << replaceFrom << replaceSize;

    QList<QInputMethodEvent::Attribute> attributes;
    {
        QInputMethodEvent::Attribute attr_cursor(QInputMethodEvent::Cursor,
                                                0, // start
                                                1); // length
        attributes.append(attr_cursor);

        QTextCharFormat format;
        format.setFontUnderline(true);
        format.setUnderlineStyle(QTextCharFormat::SingleUnderline);
        QInputMethodEvent::Attribute attr_format(QInputMethodEvent::TextFormat,
                                                0,
                                                replaceSize,
                                                format);
        attributes.append(attr_format);
    }

    QInputMethodEvent e1(QString(), attributes);
    e1.setCommitString(inputStr, replaceFrom, replaceSize);
    QCoreApplication::sendEvent(m_focusObject, &e1);

    m_preeditString.clear();
 }

QT_END_NAMESPACE
