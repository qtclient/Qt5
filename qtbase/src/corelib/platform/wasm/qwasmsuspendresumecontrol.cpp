// Copyright (C) 2025 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "qwasmsuspendresumecontrol_p.h"
#include "qstdweb_p.h"

#include <emscripten.h>
#include <emscripten/val.h>
#include <emscripten/bind.h>

using emscripten::val;

/*
    QWasmSuspendResumeControl controls asyncify suspend and resume when handling native events.

    The class supports registering C++ event handlers, and creates a corresponding
    JavaScript event handler which can be passed to addEventListener() or similar
    API:

      auto handler = [](emscripten::val argument){
         // handle event
      };
      uint32_t index = control->registerEventHandler(handler);
      element.call<void>("addEventListener", "eventname", control->jsEventHandlerAt(index));

    The wasm instance suspends itself by calling the suspend() function, which resumes
    and returns whenever there was a native event. Call sendPendingEvents() to send
    the native event and invoke the C++ event handlers.

      // about to suspend
      control->suspend(); // <- instance/app sleeps here
      // was resumed, send event(s)
      control->sendPendingEvents();

    QWasmSuspendResumeControl also supports the case where the wasm instance returns
    control to the browser's event loop (without suspending), and will call the C++
    event handlers directly in that case.
*/

QWasmSuspendResumeControl *QWasmSuspendResumeControl::s_suspendResumeControl = nullptr;

// Setup/constructor function for Module.suspendResumeControl.
// FIXME if assigning to the Module object from C++ is/becomes possible
// then this does not need to be a separate JS function.
void qtSuspendResumeControlClearJs() {
    EM_ASM({
        Module.qtSuspendResumeControl = ({
            resume: null,
            asyncifyEnabled: false, // asyncify 1 or JSPI enabled
            eventHandlers: {},
            pendingEvents: [],
        });
    });
}

// Suspends the calling thread
EM_ASYNC_JS(void, qtSuspendJs, (), {
    return new Promise(resolve => {
        Module.qtSuspendResumeControl.resume = resolve;
    });
});

// Registers a JS event handler which when called registers its index
// as the "current" event handler, and then resumes the wasm instance.
// The wasm instance will then call the C++ event after it is resumed.
void qtRegisterEventHandlerJs(int index) {
    EM_ASM({
        let index = $0;
        let control = Module.qtSuspendResumeControl;
        // A queued event can reach its C++ handler after the browser finished
        // dispatching it. By then an event retargeted out of Qt's shadow DOM
        // has target == null and composedPath() == [] (DOM "clear targets"),
        // so pin both to their dispatch-time values while still in dispatch.
        let pinDispatchState = (arg) => {
            if (!(arg instanceof Event) || Object.getOwnPropertyDescriptor(arg, "target"))
                return;
            try {
                const target = arg.target;
                const path = arg.composedPath();
                Object.defineProperty(arg, "target", { value: target, configurable: true });
                Object.defineProperty(arg, "composedPath", { value: () => path, configurable: true });
            } catch (e) {
            }
        };
        // The C++ handler's preventDefault() is a no-op for a queued event, so
        // cancel now the defaults Qt cancels when it handles the event in time:
        //  - pointerdown on a Qt element: the default (compatibility) mousedown
        //    moves focus off Qt's focus helper / IME input element, after which
        //    key events never reach Qt (and the mobile keyboard closes again);
        //  - contextmenu: Qt always suppresses the native menu;
        //  - keydown outside IME composition and without Ctrl/Meta (native
        //    clipboard and browser shortcuts stay native): Qt's focus targets
        //    are editable, so a held key otherwise opens the macOS press-and-hold
        //    accent popup.
        let cancelLateDefaults = (arg) => {
            if (!(arg instanceof Event) || !arg.cancelable || arg.defaultPrevented)
                return;
            const top = arg.composedPath()[0];
            const cls = top && typeof top.className === "string" ? top.className : "";
            if (!cls.startsWith("qt-"))
                return;
            if (arg.type === "pointerdown" || arg.type === "contextmenu")
                arg.preventDefault();
            else if (arg.type === "keydown" && !arg.isComposing && arg.keyCode !== 229
                     && !arg.ctrlKey && !arg.metaKey)
                arg.preventDefault();
        };
        // Mobile keyboard policy (with QWasmInputContext, touch input): the
        // virtual keyboard opens when the user taps the focused text field,
        // never because a text item merely holds Qt focus. iOS Safari raises
        // the keyboard only for focus() on the user-gesture stack, and JSPI runs
        // the C++ handlers after dispatch, so the decision is made here, while
        // the browser dispatches the touch:
        //  - QWasmInputContext marks the IME input with data-qt-text-field and
        //    sizes it to the field (invisible, below the canvas);
        //  - a press or release inside that rectangle focuses it (the release
        //    covers a tap on another field: Qt moved focus there on the press);
        //  - a tap (not a drag) elsewhere hands focus back to the window's
        //    focus helper, which closes the keyboard, once Qt had its turn.
        // Nothing else focuses the input on touch, so taps and drags on lists,
        // the map or buttons never open the keyboard or cancel the gesture.
        // Parenthesized: a comma outside parentheses would split EM_ASM's
        // macro arguments.
        let imeGesture = ({ x: 0, y: 0, moved: false });
        let deepActiveElement = (() => {
            let active = document.activeElement;
            while (active && active.shadowRoot && active.shadowRoot.activeElement)
                active = active.shadowRoot.activeElement;
            return active;
        });
        let syncImeFocusOnGesture = ((arg) => {
            if (!(arg instanceof Event))
                return;
            const type = arg.type;
            if (type !== "pointerdown" && type !== "pointerup" && type !== "pointermove")
                return;
            if (arg.pointerType !== "touch" && arg.pointerType !== "pen")
                return;
            if (type === "pointermove") {
                if (Math.abs(arg.clientX - imeGesture.x) > 10 || Math.abs(arg.clientY - imeGesture.y) > 10)
                    imeGesture.moved = true;
                return;
            }
            if (type === "pointerdown")
                imeGesture = { x: arg.clientX, y: arg.clientY, moved: false };
            try {
                let win = null;
                for (const node of arg.composedPath()) {
                    if (node && node.classList && node.classList.contains("qt-window")) {
                        win = node;
                        break;
                    }
                }
                if (!win)
                    return;
                const input = win.querySelector(":scope > .qt-window-input-element");
                const helper = win.querySelector(":scope > .qt-window-focus-helper");
                if (!input)
                    return;
                const inside = () => {
                    if (!input.hasAttribute("data-qt-text-field"))
                        return false;
                    const r = input.getBoundingClientRect();
                    const slop = 8;
                    return r.width > 1 && arg.clientX >= r.left - slop && arg.clientX <= r.right + slop
                        && arg.clientY >= r.top - slop && arg.clientY <= r.bottom + slop;
                };
                if (inside()) {
                    // Focused without a gesture (e.g. before the first touch)
                    // means no keyboard on iOS: focus again inside this one.
                    if (deepActiveElement() === input && input.qtKeyboardShown)
                        return;
                    if (deepActiveElement() === input)
                        input.blur();
                    input.focus({ preventScroll: true });
                    if (!input.qtKeyboardListener) {
                        input.qtKeyboardListener = true;
                        input.addEventListener("blur", () => { input.qtKeyboardShown = false; });
                    }
                    input.qtKeyboardShown = true;
                    return;
                }
                if (type === "pointerup" && !imeGesture.moved && deepActiveElement() === input) {
                    // Let Qt handle the tap first: it may have moved focus to
                    // another field, whose rectangle then holds this point.
                    const x = arg.clientX, y = arg.clientY;
                    setTimeout(() => {
                        if (deepActiveElement() !== input || !input.hasAttribute("data-qt-text-field"))
                            return;
                        const r = input.getBoundingClientRect();
                        if (x >= r.left - 8 && x <= r.right + 8 && y >= r.top - 8 && y <= r.bottom + 8)
                            return;
                        if (helper)
                            helper.focus({ preventScroll: true });
                        else
                            input.blur();
                    }, 50);
                }
            } catch (e) {
            }
        });
        let handler = (arg) => {

            pinDispatchState(arg);
            syncImeFocusOnGesture(arg);

            // Add event to event queue
            control.pendingEvents.push({
                index: index,
                arg: arg
            });

            // Handle the event based on instance state and asyncify flag
            if (control.resume) {
                // The instance is suspended in processEvents(), resume and process the event
                const resume = control.resume;
                control.resume = null;
                resume();
            } else {
                if (control.asyncifyEnabled) {
                    // The instance is either not suspended or is supended outside of processEvents()
                    // (e.g. on emscripten_sleep()). Currently there is no way to determine
                    // which state the instance is in. Keep the event in the event queue to be
                    // processed on the next processEvents() call.
                    // FIXME: call event handler here if we can determine that the instance
                    // is not suspended.
                    cancelLateDefaults(arg);
                } else {
                    // The instance is not suspended, call the handler directly
                    Module.qtSendPendingEvents();
                }
            }
        };
        control.eventHandlers[index] = handler;
    }, index);
}

QWasmSuspendResumeControl::QWasmSuspendResumeControl()
{
#if QT_CONFIG(thread)
    Q_ASSERT(emscripten_is_main_runtime_thread());
#endif
    qtSuspendResumeControlClearJs();
    suspendResumeControlJs().set("asyncifyEnabled", qstdweb::haveAsyncify());
    Q_ASSERT(!QWasmSuspendResumeControl::s_suspendResumeControl);
    QWasmSuspendResumeControl::s_suspendResumeControl = this;
}

QWasmSuspendResumeControl::~QWasmSuspendResumeControl()
{
    qtSuspendResumeControlClearJs();
    Q_ASSERT(QWasmSuspendResumeControl::s_suspendResumeControl);
    QWasmSuspendResumeControl::s_suspendResumeControl = nullptr;
}

QWasmSuspendResumeControl *QWasmSuspendResumeControl::get()
{
    Q_ASSERT_X(s_suspendResumeControl, "QWasmSuspendResumeControl", "Must create a QWasmSuspendResumeControl instance first");
    return s_suspendResumeControl;
}

// Registers a C++ event handler.
uint32_t QWasmSuspendResumeControl::registerEventHandler(std::function<void(val)> handler)
{
    static uint32_t i = 0;
    ++i;
    m_eventHandlers.emplace(i, std::move(handler));
    qtRegisterEventHandlerJs(i);
    return i;
}

// Removes a C++ event handler
void QWasmSuspendResumeControl::removeEventHandler(uint32_t index)
{
    m_eventHandlers.erase(index);
    suspendResumeControlJs()["eventHandlers"].set(index, val::null());
}

// Returns the JS event handler for the given index
val QWasmSuspendResumeControl::jsEventHandlerAt(uint32_t index)
{
    return suspendResumeControlJs()["eventHandlers"][index];
}

emscripten::val QWasmSuspendResumeControl::suspendResumeControlJs()
{
    return val::module_property("qtSuspendResumeControl");
}

// Suspends the calling thread.
void QWasmSuspendResumeControl::suspend()
{
    qtSuspendJs();
}

// Sends any pending events. Returns true if an event was sent, false otherwise.
int QWasmSuspendResumeControl::sendPendingEvents()
{
#if QT_CONFIG(thread)
    Q_ASSERT(emscripten_is_main_runtime_thread());
#endif
    emscripten::val pendingEvents = suspendResumeControlJs()["pendingEvents"];
    int count = pendingEvents["length"].as<int>();
    bool sent = false;
    while (count-- > 0) {
        // Grab one event (handler and arg), and call it. A handler may re-enter
        // processEvents() (a nested event loop) and send the rest of the queue,
        // and may remove handlers whose events are still queued.
        emscripten::val event = pendingEvents.call<val>("shift");
        if (event.isUndefined())
            break;
        auto it = m_eventHandlers.find(event["index"].as<int>());
        if (it == m_eventHandlers.end())
            continue;
        sent = true;
        it->second(event["arg"]);
    }
    return sent;
}

void qtSendPendingEvents()
{
    if (QWasmSuspendResumeControl::s_suspendResumeControl)
        QWasmSuspendResumeControl::s_suspendResumeControl->sendPendingEvents();
}

EMSCRIPTEN_BINDINGS(qtSuspendResumeControl) {
    emscripten::function("qtSendPendingEvents", qtSendPendingEvents QT_WASM_EMSCRIPTEN_ASYNC);
}

//
// The EventCallback class registers a callback function for an event on an html element.
//
QWasmEventHandler::QWasmEventHandler(emscripten::val element, const std::string &name, std::function<void(emscripten::val)> handler)
:m_element(element)
,m_name(name)
{
    QWasmSuspendResumeControl *suspendResume = QWasmSuspendResumeControl::get();
    Q_ASSERT(suspendResume); // must construct the event dispatcher or platform integration first
    m_eventHandlerIndex = suspendResume->registerEventHandler(std::move(handler));
    m_element.call<void>("addEventListener", m_name, suspendResume->jsEventHandlerAt(m_eventHandlerIndex));
}

QWasmEventHandler::~QWasmEventHandler()
{
    // Do nothing if this instance is default-constructed, or was moved from.
    if (m_element.isUndefined())
        return;

    QWasmSuspendResumeControl *suspendResume = QWasmSuspendResumeControl::get();
    Q_ASSERT(suspendResume);
    m_element.call<void>("removeEventListener", m_name, suspendResume->jsEventHandlerAt(m_eventHandlerIndex));
    suspendResume->removeEventHandler(m_eventHandlerIndex);
}

QWasmEventHandler::QWasmEventHandler(QWasmEventHandler&& other) noexcept
:m_element(std::move(other.m_element))
,m_name(std::move(other.m_name))
,m_eventHandlerIndex(other.m_eventHandlerIndex)
{
    other.m_element = emscripten::val();
    other.m_name = emscripten::val();
    other.m_eventHandlerIndex = 0;
}

QWasmEventHandler& QWasmEventHandler::operator=(QWasmEventHandler&& other) noexcept
{
    m_element = std::move(other.m_element);
    other.m_element = emscripten::val();
    m_name = std::move(other.m_name);
    other.m_name = emscripten::val();
    m_eventHandlerIndex = other.m_eventHandlerIndex;
    other.m_eventHandlerIndex = 0;
    return *this;
}

//
// The QWasmTimer class creates a native single-shot timer. The event handler is provided in the
// constructor and can be reused: each call setTimeout() sets a new timeout, though with the
// limitiation that there can be only one timeout at a time. (Setting a new timer clears the
// previous one).
//
QWasmTimer::QWasmTimer(QWasmSuspendResumeControl *suspendResume, std::function<void()> handler)
    :m_suspendResume(suspendResume)
{
    auto wrapper = [handler = std::move(handler), this](val argument) {
        Q_UNUSED(argument); // no argument for timers
        Q_ASSERT(m_timerId);
        m_timerId = 0;
        handler();
    };

    m_handlerIndex = m_suspendResume->registerEventHandler(std::move(wrapper));
}

QWasmTimer::~QWasmTimer()
{
    clearTimeout();
    m_suspendResume->removeEventHandler(m_handlerIndex);
}

void QWasmTimer::setTimeout(std::chrono::milliseconds timeout)
{
    if (hasTimeout())
        clearTimeout();
    val jsHandler = QWasmSuspendResumeControl::get()->jsEventHandlerAt(m_handlerIndex);
    using ArgType = double; // emscripten::val::call() does not support int64_t
    ArgType timoutValue = static_cast<ArgType>(timeout.count());
    ArgType timerId = val::global("window").call<ArgType>("setTimeout", jsHandler, timoutValue);
    m_timerId = static_cast<int64_t>(std::round(timerId));
}

bool QWasmTimer::hasTimeout()
{
    return m_timerId > 0;
}

void QWasmTimer::clearTimeout()
{
    val::global("window").call<void>("clearTimeout", double(m_timerId));
    m_timerId = 0;
}
