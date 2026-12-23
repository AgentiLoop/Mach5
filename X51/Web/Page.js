// What pages find in X51's web engine besides the language itself: the window, the document and
// its elements, events, timers and requests. Script.c gives what only it can do as `native`.
// The Makefile turns this into PageScript.h.
(function (native, window) {
"use strict";
const define = Object.defineProperty, hidden = Symbol("hidden");
const copy = (to, from) => { for (const key of Reflect.ownKeys(from)) define(to, key, Object.getOwnPropertyDescriptor(from, key)); };
const give = (to, members) => { for (const key in members) define(to, key, { value: members[key], writable: true, configurable: true, enumerable: false }); };
const tag = (thing, name) => define(thing, Symbol.toStringTag, { value: name, configurable: true });
const expose = things => {
    give(window, things);
    for (const name in things) if (/^[A-Z]/.test(name) && things[name]?.prototype && !Object.hasOwn(things[name].prototype, Symbol.toStringTag)) tag(things[name].prototype, name);     // some ask what things are by this
};
const small = text => String(text).toLowerCase();
const fail = (name, text) => { throw new DOMException(text, name); };
const traceOf = problem => {
    let text = "";
    for (let depth = 0; problem?.stack && depth < 4; depth++) { text += "\n" + problem.stack; problem = problem.cause; if (problem) text += "caused by " + problem; }
    return text;
};
const report = problem => {
    native.note("error: " + (problem && problem.message !== undefined ? (problem.name || "Error") + ": " + problem.message : problem) + traceOf(problem));
    const event = new ErrorEvent("error", { message: "Uncaught " + problem, error: problem, cancelable: true, filename: location.href });
    if (!reporting) { reporting = true; try { fire(window, event); } finally { reporting = false; } }
};
let reporting = false;

// MARK: Events

class Event {
    constructor(type, init = {}) {
        this.type = String(type);
        this.bubbles = !!init?.bubbles; this.cancelable = !!init?.cancelable; this.composed = !!init?.composed;
        this.target = this.currentTarget = null; this.eventPhase = 0; this.defaultPrevented = false;
        this.timeStamp = performance.now(); this.isTrusted = false;
        define(this, hidden, { value: { stops: 0, path: [] } });
    }
    get srcElement() { return this.target; }
    get returnValue() { return !this.defaultPrevented; }
    set returnValue(value) { if (!value) this.preventDefault(); }
    get cancelBubble() { return this[hidden].stops > 0; }
    set cancelBubble(value) { if (value) this.stopPropagation(); }
    preventDefault() { if (this.cancelable && !this[hidden].isPassive) this.defaultPrevented = true; }
    stopPropagation() { this[hidden].stops = Math.max(1, this[hidden].stops); }
    stopImmediatePropagation() { this[hidden].stops = 2; }
    composedPath() { return this[hidden].path.slice(); }
    initEvent(type, bubbles, cancelable) { this.type = type; this.bubbles = !!bubbles; this.cancelable = !!cancelable; }
}
give(Event, { NONE: 0, CAPTURING_PHASE: 1, AT_TARGET: 2, BUBBLING_PHASE: 3 });
give(Event.prototype, { NONE: 0, CAPTURING_PHASE: 1, AT_TARGET: 2, BUBBLING_PHASE: 3 });
const eventKind = (base, defaults) => class extends base {
    constructor(type, init = {}) { super(type, init); for (const key in defaults) this[key] = init?.[key] ?? defaults[key]; }
};
const named = (name, kind) => { define(kind, "name", { value: name }); expose({ [name]: kind }); return kind; };
const UIEvent = named("UIEvent", eventKind(Event, { view: null, detail: 0 }));
const keysHeld = { ctrlKey: false, shiftKey: false, altKey: false, metaKey: false };
const MouseEvent = named("MouseEvent", eventKind(UIEvent, { clientX: 0, clientY: 0, screenX: 0, screenY: 0, button: 0, buttons: 0, relatedTarget: null, movementX: 0, movementY: 0, ...keysHeld }));
give(MouseEvent.prototype, { getModifierState(key) { return !!({ Shift: this.shiftKey, Control: this.ctrlKey, Alt: this.altKey, Meta: this.metaKey })[key]; } });
for (const [name, axis] of [["pageX", "clientX"], ["pageY", "clientY"], ["x", "clientX"], ["y", "clientY"], ["offsetX", "clientX"], ["offsetY", "clientY"], ["layerX", "clientX"], ["layerY", "clientY"]])
    define(MouseEvent.prototype, name, { configurable: true, get() {
        if (name === "pageY") return this.clientY + window.scrollY;
        if (name.startsWith("offset")) { const box = this.target?.getBoundingClientRect?.(); return this[axis] - (box ? name === "offsetX" ? box.left : box.top : 0); }
        return this[axis];
    } });
const PointerEvent = named("PointerEvent", eventKind(MouseEvent, { pointerId: 1, pointerType: "mouse", isPrimary: true, width: 1, height: 1, pressure: 0 }));
const WheelEvent = named("WheelEvent", eventKind(MouseEvent, { deltaX: 0, deltaY: 0, deltaZ: 0, deltaMode: 0 }));
const KeyboardEvent = named("KeyboardEvent", eventKind(UIEvent, { key: "", code: "", location: 0, repeat: false, isComposing: false, keyCode: 0, which: 0, charCode: 0, ...keysHeld }));
give(KeyboardEvent.prototype, { getModifierState: MouseEvent.prototype.getModifierState });
const FocusEvent = named("FocusEvent", eventKind(UIEvent, { relatedTarget: null }));
const InputEvent = named("InputEvent", eventKind(UIEvent, { data: null, inputType: "", isComposing: false }));
const CustomEvent = named("CustomEvent", eventKind(Event, { detail: null }));
give(CustomEvent.prototype, { initCustomEvent(type, bubbles, cancelable, detail) { this.initEvent(type, bubbles, cancelable); this.detail = detail; } });
const ErrorEvent = named("ErrorEvent", eventKind(Event, { message: "", filename: "", lineno: 0, colno: 0, error: null }));
const SubmitEvent = named("SubmitEvent", eventKind(Event, { submitter: null }));
for (const [name, defaults] of Object.entries({
    MessageEvent: { data: null, origin: "", lastEventId: "", source: null, ports: [] }, PopStateEvent: { state: null }, HashChangeEvent: { oldURL: "", newURL: "" }, ProgressEvent: { lengthComputable: false, loaded: 0, total: 0 },
    PromiseRejectionEvent: { promise: null, reason: undefined }, PageTransitionEvent: { persisted: false }, StorageEvent: { key: null, oldValue: null, newValue: null, url: "", storageArea: null }, TransitionEvent: { propertyName: "", elapsedTime: 0, pseudoElement: "" },
    AnimationEvent: { animationName: "", elapsedTime: 0, pseudoElement: "" }, ToggleEvent: { oldState: "", newState: "" }, ClipboardEvent: { clipboardData: null }, DragEvent: { dataTransfer: null }, TouchEvent: { touches: [], targetTouches: [], changedTouches: [] }, MediaQueryListEvent: { matches: false, media: "" }
})) named(name, eventKind(Event, defaults));

const listenerKey = Symbol("listeners"), handlerKey = Symbol("handlers");
class EventTarget {
    addEventListener(type, listener, options) {
        if (listener == null) return;
        const uses = typeof options === "object" && options !== null ? options : { capture: !!options }, capture = !!uses.capture;
        if (uses.signal?.aborted) return;
        const target = this ?? window;
        if (!target[listenerKey]) define(target, listenerKey, { value: new Map() });
        const map = target[listenerKey];
        let list = map.get(type = String(type));
        if (!list) map.set(type, list = []);
        if (list.some(one => one.listener === listener && one.capture === capture)) return;
        list.push({ listener, capture, once: !!uses.once, passive: !!uses.passive, isOff: false });
        uses.signal?.addEventListener("abort", () => target.removeEventListener(type, listener, capture));
    }
    removeEventListener(type, listener, options) {
        const capture = !!(typeof options === "object" && options !== null ? options.capture : options), list = (this ?? window)[listenerKey]?.get(String(type));
        const place = list ? list.findIndex(one => one.listener === listener && one.capture === capture) : -1;
        if (place >= 0) { list[place].isOff = true; list.splice(place, 1); }
    }
    dispatchEvent(event) {
        if (!(event instanceof Event)) throw new TypeError("dispatchEvent needs an Event");
        event.isTrusted = false;
        return perform(this ?? window, event);
    }
}
const callListeners = (target, event, isCapturing) => {
    const list = target[listenerKey]?.get(event.type);
    event.currentTarget = target;
    if (list?.length) for (const one of list.slice()) {
        if (one.isOff || one.capture !== isCapturing) continue;
        if (one.once) target.removeEventListener(event.type, one.listener, one.capture);
        event[hidden].isPassive = one.passive;
        try { if (typeof one.listener === "function") one.listener.call(target, event); else one.listener.handleEvent?.(event); } catch (problem) { report(problem); }
        event[hidden].isPassive = false;
        if (event[hidden].stops === 2) return;
    }
    if (isCapturing) return;
    const handler = handlerOf(target, event.type);
    if (!handler) return;
    try {
        const result = event.type === "error" && target === window ? handler.call(target, event.message, event.filename, event.lineno, event.colno, event.error) : handler.call(target, event);
        if (result === false && event.cancelable) event.defaultPrevented = true;
        if (event.type === "beforeunload" && result != null) event.defaultPrevented = true;
    } catch (problem) { report(problem); }
};
// `onclick` and the like: what a script put there, or what the attribute says.
const handlerOf = (target, type) => {
    const own = target[handlerKey], name = "on" + type;
    if (own && type in own && !own[type]?.isWritten) return typeof own[type] === "function" ? own[type] : null;
    const source = target instanceof Element ? target.getAttribute(name) : null;
    if (source === null) return target === window && document.body && ["load", "resize", "hashchange", "popstate", "scroll", "beforeunload"].includes(type) ? handlerOf(document.body, type) : null;
    if (own?.[type]?.source === source) return own[type].made;
    let made = null;
    try { made = new Function("event", "with (document) with (this.form ?? {}) with (this) { " + source + "\n}"); } catch (problem) { report(problem); }
    (target[handlerKey] ?? (define(target, handlerKey, { value: {} }), target[handlerKey]))[type] = { isWritten: true, source, made };
    return made;
};
const handlerNames = "abort animationend animationiteration animationstart auxclick beforeinput blur cancel canplay change click close contextmenu copy cut dblclick drag dragend dragenter dragleave dragover dragstart drop ended error focus focusin focusout formdata input invalid keydown keypress keyup load loadeddata loadedmetadata loadstart mousedown mouseenter mouseleave mousemove mouseout mouseover mouseup mousewheel paste pause play playing pointercancel pointerdown pointerenter pointerleave pointermove pointerout pointerover pointerup progress readystatechange reset resize scroll scrollend search select selectionchange selectstart submit timeupdate toggle touchcancel touchend touchmove touchstart transitionend volumechange waiting wheel".split(" ");
const addHandlers = (target, names) => {
    for (const type of names) define(target, "on" + type, { configurable: true, enumerable: true, get() { return handlerOf(this ?? window, type); }, set(value) {
        const self = this ?? window;
        if (!self[handlerKey]) define(self, handlerKey, { value: {} });
        self[handlerKey][type] = typeof value === "function" ? value : null;
    } });
};
const perform = (target, event) => {
    const path = [target], state = event[hidden];
    if (target instanceof Node) {
        for (let node = target.parentNode; node; node = node.parentNode) path.push(node);
        if (path.at(-1) === document && event.type !== "load") path.push(window);
    }
    event.target = target; event.defaultPrevented = false; state.path = path; state.stops = 0;
    event.eventPhase = 1;
    for (let index = path.length - 1; index > 0 && !state.stops; index--) callListeners(path[index], event, true);
    if (!state.stops) { event.eventPhase = 2; callListeners(target, event, true); if (state.stops < 2) callListeners(target, event, false); }
    event.eventPhase = 3;
    if (event.bubbles) for (let index = 1; index < path.length && !state.stops; index++) callListeners(path[index], event, false);
    event.eventPhase = 0; event.currentTarget = null;
    return !event.defaultPrevented;
};
const fire = (target, event) => { event.isTrusted = true; return perform(target, event); };
const simple = (target, type, bubbles = false, cancelable = false) => fire(target, new Event(type, { bubbles, cancelable }));
expose({ Event, EventTarget });
class AbortSignal extends EventTarget {
    aborted = false; reason = undefined;
    throwIfAborted() { if (this.aborted) throw this.reason; }
    static abort(reason) { const controller = new AbortController(); controller.abort(reason); return controller.signal; }
    static timeout(pause) { const controller = new AbortController(); setTimeout(() => controller.abort(new DOMException("It took too long", "TimeoutError")), pause); return controller.signal; }
    static any(signals) { const controller = new AbortController(); for (const one of signals) if (one.aborted) controller.abort(one.reason); else one.addEventListener("abort", () => controller.abort(one.reason)); return controller.signal; }
}
addHandlers(AbortSignal.prototype, ["abort"]);
class AbortController {
    signal = new AbortSignal();
    abort(reason) {
        if (this.signal.aborted) return;
        this.signal.aborted = true; this.signal.reason = reason ?? new DOMException("It was aborted", "AbortError");
        simple(this.signal, "abort");
    }
}
expose({ AbortSignal, AbortController });

// MARK: Nodes

class Node extends EventTarget {
    constructor() { super(); throw new TypeError("Illegal constructor"); }
    get ownerDocument() { return this === document ? null : document; }
    get baseURI() { return document.baseURI; }
    getRootNode() { let node = this; while (node.parentNode) node = node.parentNode; return node; }
    isSameNode(other) { return this === other; }
    isEqualNode(other) { return !!other && this.nodeType === other.nodeType && (this.outerHTML ?? this.nodeValue) === (other.outerHTML ?? other.nodeValue); }
    replaceChild(node, old) { const next = old.nextSibling === node ? node.nextSibling : old.nextSibling; this.removeChild(old); this.insertBefore(node, next); return old; }
    normalize() {
        for (let node = this.firstChild; node;) {
            const next = node.nextSibling;
            if (node.nodeType === 3 && next?.nodeType === 3) { node.data += next.data; next.remove(); continue; }
            if (node.nodeType === 3 && !node.data) node.remove(); else node.normalize?.();
            node = next;
        }
    }
    compareDocumentPosition(other) {
        if (this === other) return 0;
        if (this.contains(other)) return 20;
        if (other.contains(this)) return 10;
        const pathOf = node => { const path = []; for (; node; node = node.parentNode) path.unshift(node); return path; }, mine = pathOf(this), others = pathOf(other);
        if (mine[0] !== others[0]) return 35;
        let index = 0;
        while (mine[index] === others[index]) index++;
        for (let node = mine[index]; node; node = node.nextSibling) if (node === others[index]) return 4;
        return 2;
    }
    get namespaceURI() { return native.isSvg(this) ? "http://www.w3.org/2000/svg" : "http://www.w3.org/1999/xhtml"; }
}
const nodeKinds = { ELEMENT_NODE: 1, ATTRIBUTE_NODE: 2, TEXT_NODE: 3, CDATA_SECTION_NODE: 4, COMMENT_NODE: 8, DOCUMENT_NODE: 9, DOCUMENT_TYPE_NODE: 10, DOCUMENT_FRAGMENT_NODE: 11, DOCUMENT_POSITION_DISCONNECTED: 1, DOCUMENT_POSITION_PRECEDING: 2, DOCUMENT_POSITION_FOLLOWING: 4, DOCUMENT_POSITION_CONTAINS: 8, DOCUMENT_POSITION_CONTAINED_BY: 16 };
give(Node, nodeKinds); give(Node.prototype, nodeKinds); copy(Node.prototype, native.node);

const nodesOf = things => {
    if (things.length === 1) return typeof things[0] === "object" && things[0] instanceof Node ? things[0] : document.createTextNode(things[0]);
    const part = document.createDocumentFragment();
    for (const thing of things) part.appendChild(thing instanceof Node ? thing : document.createTextNode(thing));
    return part;
};
const childMembers = {
    remove() { this.parentNode?.removeChild(this); },
    before(...things) { const parent = this.parentNode; if (parent) parent.insertBefore(nodesOf(things), this); },
    after(...things) { const parent = this.parentNode; if (parent) parent.insertBefore(nodesOf(things), this.nextSibling); },
    replaceWith(...things) { const parent = this.parentNode; if (!parent) return; const next = this.nextSibling; this.remove(); if (things.length) parent.insertBefore(nodesOf(things), next?.parentNode === parent ? next : null); }
}, parentMembers = {
    append(...things) { if (things.length) this.appendChild(nodesOf(things)); },
    prepend(...things) { if (things.length) this.insertBefore(nodesOf(things), this.firstChild); },
    replaceChildren(...things) { this.textContent = ""; if (things.length) this.appendChild(nodesOf(things)); }
};

give(Node.prototype, { lookupNamespaceURI: () => null, lookupPrefix: () => null, isDefaultNamespace: space => space === "http://www.w3.org/1999/xhtml" });
class CharacterData extends Node {
    get length() { return this.data.length; }
    appendData(text) { this.data += text; }
    deleteData(start, count) { this.replaceData(start, count, ""); }
    insertData(start, text) { this.replaceData(start, 0, text); }
    replaceData(start, count, text) { const data = this.data; this.data = data.slice(0, start) + text + data.slice(start + count); }
    substringData(start, count) { return this.data.substr(start, count); }
    get nextElementSibling() { let node = this.nextSibling; while (node && node.nodeType !== 1) node = node.nextSibling; return node; }
    get previousElementSibling() { let node = this.previousSibling; while (node && node.nodeType !== 1) node = node.previousSibling; return node; }
}
give(CharacterData.prototype, childMembers);
class Text extends CharacterData {
    constructor(text = "") { return document.createTextNode(text); }
    splitText(start) { const rest = document.createTextNode(this.data.slice(start)); this.data = this.data.slice(0, start); this.parentNode?.insertBefore(rest, this.nextSibling); return rest; }
    get wholeText() { return this.data; }
}
class Comment extends CharacterData { constructor(text = "") { return document.createComment(text); } }

class DOMTokenList {
    constructor(element, name) { define(this, hidden, { value: { element, name } }); }
    get value() { return this[hidden].element.getAttribute(this[hidden].name) ?? ""; }
    set value(text) { this[hidden].element.setAttribute(this[hidden].name, text); }
    get length() { return wordsOf(this).length; }
    item(index) { return wordsOf(this)[index] ?? null; }
    contains(word) { return wordsOf(this).includes(String(word)); }
    add(...words) { const list = wordsOf(this), count = list.length; for (const word of words) if (!list.includes(checkWord(word))) list.push(String(word)); if (list.length !== count) this.value = list.join(" "); }
    remove(...words) { const list = wordsOf(this), rest = list.filter(word => !words.some(other => checkWord(other) === word)); if (rest.length !== list.length) this.value = rest.join(" "); }
    toggle(word, force) { const has = this.contains(checkWord(word)); if (force !== undefined ? !!force === has : false) return has; if (has) this.remove(word); else this.add(word); return !has; }
    replace(old, word) { const list = wordsOf(this), place = list.indexOf(old); if (place < 0) return false; list[place] = word; this.value = [...new Set(list)].join(" "); return true; }
    supports() { return true; }
    forEach(call, self) { wordsOf(this).forEach((word, index) => call.call(self, word, index, this)); }
    toString() { return this.value; }
    [Symbol.iterator]() { return wordsOf(this)[Symbol.iterator](); }
    keys() { return wordsOf(this).keys(); } values() { return wordsOf(this).values(); } entries() { return wordsOf(this).entries(); }
}
const wordsOf = list => [...new Set(list.value.split(/[ \t\n\f\r]+/).filter(Boolean))];
const checkWord = word => { word = String(word); if (!word) fail("SyntaxError", "The word is empty"); if (/\s/.test(word)) fail("InvalidCharacterError", "There is a space in the word"); return word; };
for (let index = 0; index < 12; index++) define(DOMTokenList.prototype, index, { configurable: true, get() { return wordsOf(this)[index]; } });

// What is in a style attribute or a rule, as a list of names and values.
const readDeclarations = text => {
    const list = new Map();
    for (const part of String(text ?? "").replace(/\/\*[^]*?\*\//g, "").match(/(?:[^;"'(]|"(?:[^"\\]|\\.)*"|'(?:[^'\\]|\\.)*'|\((?:[^()"']|"[^"]*"|'[^']*'|\([^()]*\))*\))+/g) ?? []) {
        const colon = part.indexOf(":"), name = part.slice(0, colon).trim();
        if (colon < 1 || !name) continue;
        const value = part.slice(colon + 1).trim(), isImportant = /\s*!\s*important$/i.test(value);
        if (value) list.set(name.startsWith("--") ? name : small(name), { value: value.replace(/\s*!\s*important$/i, ""), priority: isImportant ? "important" : "" });
    }
    return list;
};
const writeDeclarations = list => [...list].map(([name, one]) => name + ": " + one.value + (one.priority ? " !important" : "") + ";").join(" ");
const cssName = name => name === "cssFloat" ? "float" : name.startsWith("--") ? name : name.replace(/[A-Z]/g, letter => "-" + small(letter)).replace(/^(webkit|moz|ms)-/, "-$1-");
const sided = { margin: "margin-", padding: "padding-", inset: "" };
class CSSStyleDeclaration {
    constructor(read, write) { define(this, hidden, { value: { read, write } }); return new Proxy(this, styleTraps); }
    get cssText() { return writeDeclarations(this[hidden].read()); }
    set cssText(text) { this[hidden].write(readDeclarations(text)); }
    get length() { return this[hidden].read().size; }
    item(index) { return [...this[hidden].read().keys()][index] ?? ""; }
    getPropertyValue(name) {
        const list = this[hidden].read(), found = list.get(name = cssName(String(name)));
        if (found) return found.value;
        const side = /^(margin|padding)-(top|right|bottom|left)$/.exec(name), whole = side && list.get(side[1])?.value.split(/\s+/);
        return whole ? whole[{ top: 0, right: 1, bottom: 2, left: 3 }[side[2]]] ?? whole[{ top: 0, right: 0, bottom: 0, left: 1 }[side[2]]] ?? whole[0] : "";
    }
    getPropertyPriority(name) { return this[hidden].read().get(cssName(String(name)))?.priority ?? ""; }
    setProperty(name, value, priority = "") {
        const list = this[hidden].read();
        name = cssName(String(name)); value = value == null ? "" : String(value).trim();
        const important = /\s*!\s*important$/i.test(value);
        if (important) return;
        if (!value) { if (!list.delete(name)) return; } else { const old = list.get(name); if (old && old.value === value && old.priority === priority) return; if (name in sided) for (const side of ["top", "right", "bottom", "left"]) list.delete(sided[name] + side); list.set(name, { value, priority: priority ? "important" : "" }); }
        this[hidden].write(list);
    }
    removeProperty(name) { const old = this.getPropertyValue(name); this.setProperty(name, ""); return old; }
    get parentRule() { return null; }
    [Symbol.iterator]() { return this[hidden].read().keys(); }
}
const styleTraps = {
    get(target, name) {
        if (typeof name === "symbol" || name in target) return Reflect.get(target, name, target);
        if (/^\d+$/.test(name)) return target.item(+name) || undefined;
        const property = cssName(name);
        return target.getPropertyValue(property) || (native.knowsProperty(property) || /^[a-z]+(-[a-z]+)*$/.test(property) && !["then", "to-json"].includes(property) ? "" : undefined);
    },
    set(target, name, value) { if (typeof name === "symbol" || name === "cssText") return Reflect.set(target, name, value, target); target.setProperty(name, value); return true; },
    has(target, name) { return typeof name === "symbol" || name in target || native.knowsProperty(cssName(name)); },
    deleteProperty(target, name) { target.removeProperty(name); return true; }
};
expose({ CSSStyleDeclaration, DOMTokenList });

class Attr { constructor(element, name) { this.ownerElement = element; this.name = this.localName = this.nodeName = name; this.specified = true; this.namespaceURI = null; this.prefix = null; }
    get value() { return this.ownerElement?.getAttribute(this.name) ?? this.kept ?? ""; } set value(text) { if (this.ownerElement) this.ownerElement.setAttribute(this.name, text); else this.kept = String(text); }
    get nodeValue() { return this.value; } get textContent() { return this.value; } get nodeType() { return 2; } }

const once = (object, key, make) => { const kept = object[key]; if (kept) return kept; const made = make(); define(object, key, { value: made }); return made; };
const keyFor = name => Symbol(name);
const classListKey = keyFor("classList"), relListKey = keyFor("relList"), styleKey = keyFor("style"), dataKey = keyFor("dataset"), sheetKey = keyFor("sheet"), shadowKey = keyFor("shadow"), optionsKey = keyFor("options");
const box = (x, y, width, height) => new DOMRect(x, y, width, height);
class DOMRect {
    constructor(x = 0, y = 0, width = 0, height = 0) { this.x = x; this.y = y; this.width = width; this.height = height; }
    get left() { return this.x; } get top() { return this.y; } get right() { return this.x + this.width; } get bottom() { return this.y + this.height; }
    toJSON() { const { x, y, width, height, left, top, right, bottom } = this; return { x, y, width, height, left, top, right, bottom }; }
    static fromRect(from = {}) { return new DOMRect(from.x, from.y, from.width, from.height); }
}
expose({ DOMRect, DOMRectReadOnly: DOMRect, Attr });

class Element extends Node {
    get classList() { return once(this, classListKey, () => new DOMTokenList(this, "class")); }
    set classList(text) { this.className = text; }
    get attributes() {
        const list = this.getAttributeNames().map(name => new Attr(this, name));
        list.item = index => list[index] ?? null; list.getNamedItem = name => list.find(one => one.name === small(name)) ?? null;
        for (const one of list) if (!(one.name in list)) list[one.name] = one;
        return list;
    }
    getAttributeNode(name) { return this.hasAttribute(name) ? new Attr(this, small(name)) : null; }
    setAttributeNode(node) { this.setAttribute(node.name, node.value); node.ownerElement = this; return null; }
    removeAttributeNode(node) { this.removeAttribute(node.name); return node; }
    getAttributeNS(space, name) { return this.getAttribute(name); }
    setAttributeNS(space, name, value) { this.setAttribute(name, value); }
    removeAttributeNS(space, name) { this.removeAttribute(name); }
    hasAttributeNS(space, name) { return this.hasAttribute(name); }
    hasAttributes() { return this.getAttributeNames().length > 0; }
    toggleAttribute(name, force) { const has = this.hasAttribute(name); if (force !== undefined && !!force === has) return has; if (has) this.removeAttribute(name); else this.setAttribute(name, ""); return !has; }
    get outerHTML() { return native.writeHtml(this, false); }
    set outerHTML(html) { this.replaceWith(native.readHtml(String(html))); }
    insertAdjacentHTML(place, html) { this.insertAdjacentElement(place, native.readHtml(String(html))); }
    insertAdjacentText(place, text) { this.insertAdjacentElement(place, document.createTextNode(text)); }
    insertAdjacentElement(place, node) {
        place = small(place);
        if (place === "beforebegin") { if (!this.parentNode) return null; this.parentNode.insertBefore(node, this); } else if (place === "afterbegin") this.insertBefore(node, this.firstChild);
        else if (place === "beforeend") this.appendChild(node); else if (place === "afterend") { if (!this.parentNode) return null; this.parentNode.insertBefore(node, this.nextSibling); } else fail("SyntaxError", "There is no such place");
        return node;
    }
    webkitMatchesSelector(text) { return this.matches(text); }
    getBoundingClientRect() { const [x, y, width, height] = native.box(this).slice(10); return box(x, y - window.scrollY, width, height); }
    getClientRects() { const own = this.getBoundingClientRect(), list = own.width || own.height ? [own] : []; list.item = index => list[index] ?? null; return list; }
    get clientWidth() { return this === document.documentElement ? window.innerWidth : Math.round(native.box(this)[4] ?? 0); }
    get clientHeight() { return this === document.documentElement || (this === document.body && document.compatMode === "BackCompat") ? window.innerHeight : Math.round(native.box(this)[5] ?? 0); }
    get clientLeft() { return 0; } get clientTop() { return 0; }
    get scrollWidth() { return this === document.documentElement ? window.innerWidth : Math.max(this.clientWidth, 0); }
    get scrollHeight() { return this === document.documentElement || this === document.body ? Math.max(native.pageHeight(), window.innerHeight) : Math.round((native.box(this)[5] ?? 0) + (native.box(this)[6] ?? 0)); }
    get scrollTop() { return this === document.documentElement || this === document.body ? window.scrollY : native.scrolled(this); }
    set scrollTop(place) { if (this === document.documentElement || this === document.body) window.scrollTo(0, place); else native.scrolled(this, +place || 0); }
    get scrollLeft() { return 0; } set scrollLeft(place) {}
    scrollTo(x, y) { this.scrollTop = typeof x === "object" ? x.top ?? this.scrollTop : y; }
    scroll(x, y) { this.scrollTo(x, y); }
    scrollBy(x, y) { this.scrollTop += (typeof x === "object" ? x.top : y) || 0; }
    scrollIntoView(how) {
        const [, y, , height] = native.box(this), view = window.innerHeight, block = how === false ? "end" : typeof how === "object" && how ? how.block ?? "start" : "start";
        if (block === "nearest" && y >= window.scrollY && y + height <= window.scrollY + view) return;
        window.scrollTo(0, block === "center" ? y - (view - height) / 2 : block === "end" ? y + height - view : y);
    }
    getAnimations() { return []; }
    animate(frames, options) { // at once as it is in the end
        const last = Array.isArray(frames) ? frames.at(-1) : null, fill = options?.fill;
        if (last && (fill === "forwards" || fill === "both")) for (const key in last) if (!["offset", "easing", "composite"].includes(key)) this.style[key] = last[key];
        const done = { playState: "finished", currentTime: 0, cancel() {}, finish() {}, play() {}, pause() {}, reverse() {}, addEventListener(type, call) { if (type === "finish") setTimeout(call, 0); }, removeEventListener() {} };
        done.finished = done.ready = Promise.resolve(done);
        setTimeout(() => done.onfinish?.(), 0);
        return done;
    }
    setPointerCapture() {} releasePointerCapture() {} hasPointerCapture() { return false; }
    checkVisibility() { const own = this.getBoundingClientRect(); return !!(own.width || own.height); }
    get prefix() { return null; } getHTML() { return this.innerHTML; } setHTMLUnsafe(html) { this.innerHTML = html; } get assignedSlot() { return null; } requestPointerLock() {} requestFullscreen() { return Promise.reject(new TypeError("Pages stay in their window")); }
    get part() { return new DOMTokenList(this, "part"); }
    get slot() { return this.getAttribute("slot") ?? ""; } set slot(name) { this.setAttribute("slot", name); }
    // Kept, but not shown: what is in the element itself is.
    attachShadow(how) { if (this[shadowKey]) fail("NotSupportedError", "It has one"); const made = document.createDocumentFragment(); Object.setPrototypeOf(made, ShadowRoot.prototype); give(made, { host: this, mode: how?.mode ?? "closed" }); define(this, shadowKey, { value: made }); return made; }
    get shadowRoot() { return this[shadowKey]?.mode === "open" ? this[shadowKey] : null; }
}
copy(Element.prototype, native.element); give(Element.prototype, childMembers); give(Element.prototype, parentMembers);

const camel = name => name.replace(/-([a-z])/g, (all, letter) => letter.toUpperCase()), dashed = name => name.replace(/[A-Z]/g, letter => "-" + small(letter));
const dataOf = element => new Proxy({}, {
    get(own, name) { return typeof name === "symbol" ? undefined : element.getAttribute("data-" + dashed(name)) ?? undefined; },
    set(own, name, value) { element.setAttribute("data-" + dashed(name), value); return true; },
    has(own, name) { return typeof name !== "symbol" && element.hasAttribute("data-" + dashed(name)); },
    deleteProperty(own, name) { element.removeAttribute("data-" + dashed(name)); return true; },
    ownKeys() { return element.getAttributeNames().filter(name => name.startsWith("data-")).map(name => camel(name.slice(5))); },
    getOwnPropertyDescriptor(own, name) { const value = typeof name === "symbol" ? null : element.getAttribute("data-" + dashed(name)); return value === null ? undefined : { value, writable: true, enumerable: true, configurable: true }; }
});
let upgrading = null;
const definitions = new Map(), definedClasses = new Map();
class HTMLElement extends Element {
    constructor() {
        if (upgrading) { const element = upgrading; upgrading = null; Object.setPrototypeOf(element, new.target.prototype); return element; }
        const name = definedClasses.get(new.target);
        if (!name) throw new TypeError("Illegal constructor");
        const element = native.createElement(name);
        Object.setPrototypeOf(element, new.target.prototype);
        return element;
    }
    get style() { return once(this, styleKey, () => new CSSStyleDeclaration(() => readDeclarations(this.getAttribute("style")), list => list.size ? this.setAttribute("style", writeDeclarations(list)) : this.removeAttribute("style"))); }
    set style(text) { this.setAttribute("style", text); }
    get dataset() { return once(this, dataKey, () => dataOf(this)); }
    get innerText() { return native.shownText(this); }
    set innerText(text) { this.textContent = ""; String(text).split("\n").forEach((line, index) => { if (index) this.appendChild(document.createElement("br")); if (line) this.appendChild(document.createTextNode(line)); }); }
    get outerText() { return this.innerText; }
    click() { if (!this.disabled) native.click(this); }
    focus() { native.focus(this); }
    blur() { if (document.activeElement === this) native.focus(null); }
    get offsetWidth() { return Math.round(native.box(this)[2]); }
    get offsetHeight() { return Math.round(native.box(this)[3]); }
    get offsetParent() {
        if (this === document.body || !native.box(this)[7]) return null;
        for (let node = this.parentElement; node; node = node.parentElement) if (node === document.body || native.style(node, "position") !== "static" || /^T(D|H|ABLE)$/.test(node.tagName)) return node;
        return null;
    }
    get offsetTop() { const around = this.offsetParent; return Math.round(native.box(this)[1] - (around && around !== document.body ? native.box(around)[1] : 0)); }
    get offsetLeft() { const around = this.offsetParent; return Math.round(native.box(this)[0] - (around && around !== document.body ? native.box(around)[0] : 0)); }
    get spellcheck() { return this.getAttribute("spellcheck") !== "false"; } set spellcheck(value) { this.setAttribute("spellcheck", !!value); } get translate() { return this.getAttribute("translate") !== "no"; } set translate(value) { this.setAttribute("translate", value ? "yes" : "no"); }
    get isContentEditable() { return false; }
    get tabIndex() { const said = this.getAttribute("tabindex"); return said !== null ? +said || 0 : /^(A|BUTTON|INPUT|SELECT|TEXTAREA|SUMMARY)$/.test(this.tagName) ? 0 : -1; }
    set tabIndex(value) { this.setAttribute("tabindex", value); }
    attachInternals() { return { setFormValue() {}, setValidity() {}, states: new Set() }; }
    showPopover() { this.style.display = "block"; } hidePopover() { this.style.display = "none"; }
}
addHandlers(HTMLElement.prototype, handlerNames);

// Properties that are an attribute: as text, whether it is there, as a number, or as an address.
const reflect = (kind, texts, truths = "", numbers = "", addresses = "") => {
    const list = names => names.split(" ").filter(Boolean).map(name => name.split("="));
    for (const [name, attribute = small(name)] of list(texts)) define(kind.prototype, name, { configurable: true, enumerable: true, get() { return this.getAttribute(attribute) ?? ""; }, set(value) { this.setAttribute(attribute, value); } });
    for (const [name, attribute = small(name)] of list(truths)) define(kind.prototype, name, { configurable: true, enumerable: true, get() { return this.hasAttribute(attribute); }, set(value) { this.toggleAttribute(attribute, !!value); } });
    for (const [name, attribute = small(name)] of list(numbers)) define(kind.prototype, name, { configurable: true, enumerable: true, get() { return parseInt(this.getAttribute(attribute)) || 0; }, set(value) { this.setAttribute(attribute, value); } });
    for (const [name, attribute = small(name)] of list(addresses)) define(kind.prototype, name, { configurable: true, enumerable: true, get() { const said = this.getAttribute(attribute); return said === null ? "" : native.resolve(said) ?? said; }, set(value) { this.setAttribute(attribute, value); } });
};
reflect(HTMLElement, "title lang dir accessKey nonce contentEditable inputMode enterKeyHint popover role ariaLabel=aria-label ariaExpanded=aria-expanded ariaHidden=aria-hidden ariaSelected=aria-selected ariaCurrent=aria-current ariaDisabled=aria-disabled", "hidden inert draggable autofocus");
const protos = native.protos, plain = HTMLElement.prototype;
const element = (name, tags, texts = "", truths = "", numbers = "", addresses = "", members = null) => {
    const kind = { [name]: class extends HTMLElement {} }[name];
    reflect(kind, texts, truths, numbers, addresses);
    if (members) copy(kind.prototype, members);
    for (const tag of tags.split(" ")) protos[tag] = kind.prototype;
    expose({ [name]: kind });
    return kind;
};
const linkMembers = {};
for (const part of ["protocol", "host", "hostname", "port", "pathname", "search", "hash", "origin", "username", "password"]) define(linkMembers, part, { configurable: true, enumerable: true, get() { try { return new URL(this.href)[part]; } catch { return part === "protocol" ? ":" : ""; } }, set(value) { try { const url = new URL(this.href); url[part] = value; this.href = url.href; } catch {} } });
element("HTMLAnchorElement", "a", "target rel download hreflang type name ping referrerPolicy", "", "", "href", { ...Object.defineProperties({}, Object.getOwnPropertyDescriptors(linkMembers)) });
copy(protos.a, linkMembers); copy(protos.a, { get text() { return this.textContent; }, set text(text) { this.textContent = text; }, toString() { return this.href; }, get relList() { return once(this, relListKey, () => new DOMTokenList(this, "rel")); } });
element("HTMLAreaElement", "area", "alt coords shape target rel", "", "", "href"); copy(protos.area, linkMembers);
for (const [name, tags] of [["HTMLDivElement", "div"], ["HTMLSpanElement", "span"], ["HTMLParagraphElement", "p"], ["HTMLHeadingElement", "h1 h2 h3 h4 h5 h6"], ["HTMLUListElement", "ul"], ["HTMLBRElement", "br"], ["HTMLHRElement", "hr"], ["HTMLPreElement", "pre"], ["HTMLHeadElement", "head"], ["HTMLHtmlElement", "html"], ["HTMLBodyElement", "body"], ["HTMLUnknownElement", "blink"], ["HTMLPictureElement", "picture"], ["HTMLDataListElement", "datalist"], ["HTMLDListElement", "dl"], ["HTMLSlotElement", "slot"]]) element(name, tags);
copy(protos.slot, { assignedNodes: () => [], assignedElements: () => [] }); reflect(window.HTMLSlotElement, "name"); reflect(window.HTMLUListElement, "type");
element("HTMLOListElement", "ol", "type", "reversed", "start"); element("HTMLLIElement", "li", "", "", "value"); element("HTMLQuoteElement", "blockquote q", "", "", "", "cite");
element("HTMLMetaElement", "meta", "name content httpEquiv=http-equiv media"); element("HTMLTitleElement", "title", "", "", "", "", { get text() { return this.textContent; }, set text(text) { this.textContent = text; } });
element("HTMLBaseElement", "base", "target", "", "", "href"); element("HTMLTimeElement", "time", "dateTime"); element("HTMLDataElement", "data", "value");
element("HTMLSourceElement", "source", "type srcset sizes media", "", "width height", "src"); element("HTMLTrackElement", "track", "kind label srclang", "default", "", "src", { get track() { return once(this, sheetKey, () => ({ cues: listLike([]), activeCues: listLike([]), mode: "disabled", addEventListener() {}, removeEventListener() {} })); }, get readyState() { return 0; } });
element("HTMLIFrameElement", "iframe", "srcdoc name allow width height loading referrerPolicy", "allowFullscreen", "", "src", { get contentWindow() { return null; }, get contentDocument() { return null; } });
element("HTMLEmbedElement", "embed", "type width height", "", "", "src"); element("HTMLObjectElement", "object", "type width height name", "", "", "data");
element("HTMLScriptElement", "script", "type charset integrity fetchPriority referrerPolicy htmlFor=for event", "defer noModule", "", "src", {
    get text() { return this.textContent; }, set text(text) { this.textContent = text; }, get async() { return this.hasAttribute("async") || this.isAsync !== false && !this.hasAttribute("src"); }, set async(value) { this.isAsync = !!value; this.toggleAttribute("async", !!value); },
    get crossOrigin() { return this.getAttribute("crossorigin"); }, set crossOrigin(value) { if (value == null) this.removeAttribute("crossorigin"); else this.setAttribute("crossorigin", value); } });
give(window.HTMLScriptElement, { supports: type => ["classic", "module", "importmap"].includes(type) });

// Sheets, and rules put into them.
class CSSStyleSheet {
    constructor(element = null) { this.ownerNode = element; this.cssRules = []; this.cssRules.item = index => this.cssRules[index] ?? null; this.type = "text/css"; this.parentStyleSheet = null; }
    get rules() { return this.cssRules; } get href() { return this.ownerNode?.href || null; } get title() { return this.ownerNode?.title || null; } get media() { return { mediaText: this.ownerNode?.media ?? "", length: 0 }; }
    get disabled() { return !!this.isOff; } set disabled(value) { this.isOff = !!value; if (this.ownerNode) native.changeSheet(this.ownerNode, null, !!value); }
    insertRule(text, index = 0) { this.cssRules.splice(index, 0, ruleOf(this, String(text))); this.renew(); return index; }
    addRule(selector, text, index = this.cssRules.length) { this.insertRule(selector + "{" + text + "}", index); return -1; }
    deleteRule(index) { this.cssRules.splice(index, 1); this.renew(); } removeRule(index) { this.deleteRule(index); }
    replaceSync(text) { this.cssRules.length = 0; for (const part of String(text).match(/[^{}]+\{(?:[^{}]|\{[^{}]*\})*\}/g) ?? []) this.cssRules.push(ruleOf(this, part)); this.renew(); }
    replace(text) { this.replaceSync(text); return Promise.resolve(this); }
    renew() { if (this.ownerNode) native.changeSheet(this.ownerNode, this.cssRules.map(rule => rule.cssText).join("\n"), !!this.isOff); }
}
const ruleOf = (sheet, text) => {
    const open = text.indexOf("{"), list = readDeclarations(text.slice(open + 1, text.lastIndexOf("}")));
    const rule = { type: text.trim()[0] === "@" ? 4 : 1, selectorText: text.slice(0, open).trim(), parentStyleSheet: sheet, parentRule: null, cssText: text };
    rule.style = new CSSStyleDeclaration(() => list, () => { rule.cssText = rule.selectorText + " { " + writeDeclarations(list) + " }"; sheet.renew(); });
    return rule;
};
expose({ CSSStyleSheet, StyleSheet: CSSStyleSheet });
const sheetMember = { get sheet() { return this.isConnected ? once(this, sheetKey, () => new CSSStyleSheet(this)) : null; } };
element("HTMLStyleElement", "style", "media type", "", "", "", sheetMember); define(protos.style, "disabled", { configurable: true, get() { return !!this.sheet?.disabled; }, set(value) { if (this.sheet) this.sheet.disabled = value; } });
element("HTMLLinkElement", "link", "rel media type as hreflang sizes integrity fetchPriority referrerPolicy", "disabled", "", "href", sheetMember);
define(protos.link, "relList", { configurable: true, get() { return once(this, relListKey, () => new DOMTokenList(this, "rel")); } });

element("HTMLImageElement", "img", "alt srcset sizes loading decoding useMap name fetchPriority referrerPolicy", "isMap", "", "src", {
    get width() { return Math.round(native.box(this)[4] ?? 0) || +this.getAttribute("width") || this.naturalWidth; }, set width(value) { this.setAttribute("width", value); },
    get height() { return Math.round(native.box(this)[5] ?? 0) || +this.getAttribute("height") || this.naturalHeight; }, set height(value) { this.setAttribute("height", value); },
    get naturalWidth() { return native.picture(this)[1]; }, get naturalHeight() { return native.picture(this)[2]; }, get complete() { return native.picture(this)[0] !== 1; }, get currentSrc() { return native.picture(this)[3]; },
    get x() { return Math.round(native.box(this)[0]); }, get y() { return Math.round(native.box(this)[1]); }, decode() { return new Promise((yes, no) => { if (this.complete) yes(); else { this.addEventListener("load", () => yes(), { once: true }); this.addEventListener("error", () => no(new DOMException("It cannot be read", "EncodingError")), { once: true }); } }); },
    get crossOrigin() { return this.getAttribute("crossorigin"); }, set crossOrigin(value) { if (value == null) this.removeAttribute("crossorigin"); else this.setAttribute("crossorigin", value); } });
expose({ Image: function (width, height) { const made = document.createElement("img"); if (width !== undefined) made.width = width; if (height !== undefined) made.height = height; return made; } });
window.Image.prototype = window.HTMLImageElement.prototype;
const media = { play() { return Promise.reject(new DOMException("There is no sound or film here", "NotSupportedError")); }, pause() {}, load() {}, canPlayType() { return ""; }, get paused() { return true; }, get duration() { return NaN; }, currentTime: 0, volume: 1, playbackRate: 1, get textTracks() { return listLike([...this.querySelectorAll("track")].map(one => one.track)); }, addTextTrack() { return { addCue() {}, removeCue() {}, cues: listLike([]), mode: "hidden" }; }, get currentSrc() { return this.src; }, get seeking() { return false; }, get videoWidth() { return 0; }, get videoHeight() { return 0; }, get readyState() { return 0; }, get networkState() { return 3; }, get ended() { return false; }, get error() { return null; }, get buffered() { return { length: 0 }; } };
element("HTMLVideoElement", "video", "preload width height", "autoplay controls loop muted playsInline", "", "src poster", media); element("HTMLAudioElement", "audio", "preload", "autoplay controls loop muted", "", "src", media);
expose({ HTMLMediaElement: window.HTMLVideoElement, Audio: function (address) { const made = document.createElement("audio"); if (address) made.src = address; return made; } });
element("HTMLCanvasElement", "canvas", "", "", "", "", { get width() { return parseInt(this.getAttribute("width") ?? 300); }, set width(value) { this.setAttribute("width", value); }, get height() { return parseInt(this.getAttribute("height") ?? 150); }, set height(value) { this.setAttribute("height", value); }, getContext() { return null; }, toDataURL() { return "data:,"; } });
element("HTMLTemplateElement", "template", "", "", "", "", { get content() { return native.contents(this); }, get innerHTML() { return native.writeHtml(this, true); }, set innerHTML(html) { this.content.replaceChildren(native.readHtml(String(html))); } });
element("HTMLDetailsElement", "details", "name", "open"); element("HTMLDialogElement", "dialog", "returnValue", "open", "", "", { show() { this.open = true; }, showModal() { this.open = true; }, close(value) { if (!this.open) return; if (value !== undefined) this.returnValue = value; this.open = false; setTimeout(() => simple(this, "close"), 0); } });
element("HTMLProgressElement", "progress", "", "", "value max"); element("HTMLMeterElement", "meter", "", "", "value min max low high optimum");
element("HTMLMapElement", "map", "name"); element("HTMLMenuElement", "menu");

// Tables.
const rowsOf = parent => [...parent.children].filter(one => one.tagName === "TR"), listLike = list => (list.item = index => list[index] ?? null, list.namedItem = name => list.find(one => one.id === name || one.name === name) ?? null, list);
const insertAt = (parent, list, tag, index = -1) => { const made = document.createElement(tag); parent.insertBefore(made, index < 0 || index >= list.length ? null : list[index]); return made; };
element("HTMLTableElement", "table", "border cellPadding cellSpacing width align", "", "", "", {
    get tBodies() { return listLike([...this.children].filter(one => one.tagName === "TBODY")); }, get tHead() { return [...this.children].find(one => one.tagName === "THEAD") ?? null; }, get tFoot() { return [...this.children].find(one => one.tagName === "TFOOT") ?? null; }, get caption() { return [...this.children].find(one => one.tagName === "CAPTION") ?? null; },
    get rows() { const parts = [...this.children]; return listLike([...parts.filter(one => one.tagName === "THEAD").flatMap(rowsOf), ...parts.flatMap(one => one.tagName === "TR" ? [one] : one.tagName === "TBODY" ? rowsOf(one) : []), ...parts.filter(one => one.tagName === "TFOOT").flatMap(rowsOf)]); },
    insertRow(index = -1) { const rows = this.rows; if (index >= 0 && index < rows.length) return insertAt(rows[index].parentNode, rowsOf(rows[index].parentNode), "tr", rowsOf(rows[index].parentNode).indexOf(rows[index])); return insertAt(this.tBodies.at(-1) ?? this.appendChild(document.createElement("tbody")), [], "tr"); },
    deleteRow(index) { this.rows.at(index)?.remove(); }, createTHead() { return this.tHead ?? insertAt(this, [this.firstChild], "thead", 0); }, createTBody() { return this.appendChild(document.createElement("tbody")); }, createTFoot() { return this.tFoot ?? this.appendChild(document.createElement("tfoot")); }, createCaption() { return this.caption ?? insertAt(this, [this.firstChild], "caption", 0); } });
element("HTMLTableSectionElement", "tbody thead tfoot", "align", "", "", "", { get rows() { return listLike(rowsOf(this)); }, insertRow(index = -1) { return insertAt(this, rowsOf(this), "tr", index); }, deleteRow(index) { rowsOf(this).at(index)?.remove(); } });
element("HTMLTableRowElement", "tr", "align", "", "", "", { get cells() { return listLike([...this.children].filter(one => /^T[DH]$/.test(one.tagName))); }, insertCell(index = -1) { return insertAt(this, this.cells, "td", index); }, deleteCell(index) { this.cells.at(index)?.remove(); },
    get rowIndex() { let table = this.parentNode; while (table && table.tagName !== "TABLE") table = table.parentNode; return table ? table.rows.indexOf(this) : -1; }, get sectionRowIndex() { return this.parentNode ? rowsOf(this.parentNode).indexOf(this) : -1; } });
element("HTMLTableCellElement", "td th", "scope abbr align", "", "", "", { get cellIndex() { return this.parentNode?.cells?.indexOf(this) ?? -1; }, get colSpan() { return parseInt(this.getAttribute("colspan")) || 1; }, set colSpan(value) { this.setAttribute("colspan", value); }, get rowSpan() { return parseInt(this.getAttribute("rowspan")) || 1; }, set rowSpan(value) { this.setAttribute("rowspan", value); } });

// Forms. What is typed and chosen is Forms.c's.
const formMember = { get form() { return native.formOf(this); } };
const labelsOf = control => [...document.querySelectorAll("label")].filter(one => one.control === control);
const validity = control => { const missing = control.required && !control.disabled && (/^(checkbox|radio)$/.test(control.type) ? !control.checked : !control.value), custom = control.customProblem ?? "", email = control.type === "email" && control.value && !/^[^@\s]+@[^@\s]+$/.test(control.value), pattern = control.pattern && control.value ? !new RegExp("^(?:" + control.pattern + ")$", "u").test(control.value) : false;
    return { valueMissing: !!missing, customError: !!custom, typeMismatch: !!email, patternMismatch: pattern, tooShort: false, tooLong: false, rangeOverflow: false, rangeUnderflow: false, stepMismatch: false, badInput: false, valid: !missing && !custom && !email && !pattern }; };
const checkMembers = {
    get validity() { return validity(this); }, get validationMessage() { return this.customProblem || (this.validity.valueMissing ? "Something has to be filled in here." : this.validity.valid ? "" : "This is not what is wanted here."); }, get willValidate() { return !this.disabled; },
    checkValidity() { if (validity(this).valid) return true; simple(this, "invalid", false, true); return false; }, reportValidity() { const isValid = this.checkValidity(); if (!isValid) this.focus(); return isValid; }, setCustomValidity(text) { this.customProblem = String(text); },
    get labels() { return listLike(labelsOf(this)); }
};
const textMembers = {
    select() { native.selection(this, 0, this.value.length); }, setSelectionRange(start, end) { native.selection(this, start, end); }, setRangeText(text, start = this.selectionStart, end = this.selectionEnd) { const value = this.value; this.value = value.slice(0, start) + text + value.slice(end); },
    get selectionStart() { return native.selection(this)[0]; }, set selectionStart(value) { native.selection(this, value, Math.max(value, this.selectionEnd)); }, get selectionEnd() { return native.selection(this)[1]; }, set selectionEnd(value) { native.selection(this, Math.min(value, this.selectionStart), value); }, get selectionDirection() { return "none"; }
};
element("HTMLInputElement", "input", "name placeholder autocomplete pattern min max step accept alt inputMode formAction formMethod defaultValue=value list", "disabled readOnly required multiple defaultChecked=checked", "size", "src", {
    get type() { const said = small(this.getAttribute("type") ?? "text"); return ["text", "password", "checkbox", "radio", "submit", "reset", "button", "file", "hidden", "image", "email", "number", "search", "tel", "url", "date", "time", "datetime-local", "month", "week", "range", "color"].includes(said) ? said : "text"; }, set type(value) { this.setAttribute("type", value); },
    get value() { return native.value(this); }, set value(text) { native.value(this, text == null ? "" : String(text)); }, get checked() { return native.checked(this); }, set checked(value) { native.checked(this, !!value); }, get indeterminate() { return !!this.isUndecided; }, set indeterminate(value) { this.isUndecided = !!value; },
    get valueAsNumber() { return this.value === "" ? NaN : +this.value; }, set valueAsNumber(value) { this.value = String(value); }, get files() { return this.type === "file" ? listLike([]) : null; }, get maxLength() { return parseInt(this.getAttribute("maxlength") ?? -1); }, set maxLength(value) { this.setAttribute("maxlength", value); }, get minLength() { return parseInt(this.getAttribute("minlength") ?? -1); },
    stepUp(count = 1) { this.value = String((+this.value || 0) + count * (+this.step || 1)); }, stepDown(count = 1) { this.stepUp(-count); }, showPicker() {} });
element("HTMLTextAreaElement", "textarea", "name placeholder autocomplete wrap", "disabled readOnly required", "", "", { get type() { return "textarea"; }, get value() { return native.value(this); }, set value(text) { native.value(this, text == null ? "" : String(text)); }, get defaultValue() { return this.textContent; }, set defaultValue(text) { this.textContent = text; }, get textLength() { return this.value.length; }, get rows() { return parseInt(this.getAttribute("rows")) || 2; }, set rows(value) { this.setAttribute("rows", value); }, get cols() { return parseInt(this.getAttribute("cols")) || 20; }, set cols(value) { this.setAttribute("cols", value); }, get maxLength() { return parseInt(this.getAttribute("maxlength") ?? -1); }, set maxLength(value) { this.setAttribute("maxlength", value); } });
element("HTMLButtonElement", "button", "name value formAction formMethod", "disabled", "", "", { get type() { const said = small(this.getAttribute("type") ?? ""); return said === "button" || said === "reset" ? said : "submit"; }, set type(value) { this.setAttribute("type", value); } });
element("HTMLSelectElement", "select", "name autocomplete", "disabled multiple required", "size", "", {
    get type() { return this.multiple ? "select-multiple" : "select-one"; }, get options() { const list = listLike([...this.querySelectorAll("option")]); list.add = (option, before) => this.add(option, before); list.remove = index => this.remove(index); define(list, "selectedIndex", { get: () => this.selectedIndex, set: value => { this.selectedIndex = value; } }); return list; },
    get length() { return this.options.length; }, set length(count) { const list = this.options; for (let index = list.length - 1; index >= count; index--) list[index].remove(); }, item(index) { return this.options[index] ?? null; }, namedItem(name) { return this.options.namedItem(name); }, get selectedOptions() { return listLike(this.options.filter(one => one.selected)); },
    get selectedIndex() { return this.options.findIndex(one => one.selected); }, set selectedIndex(index) { this.options.forEach((one, place) => { one.selected = place === +index; }); }, get value() { return this.options.find(one => one.selected)?.value ?? ""; }, set value(text) { const list = this.options, found = list.findIndex(one => one.value === String(text)); this.selectedIndex = found; },
    add(option, before = null) { if (typeof before === "number") before = this.options[before] ?? null; if (before) before.parentNode.insertBefore(option, before); else this.appendChild(option); }, remove(index) { if (index === undefined) childMembers.remove.call(this); else this.options[index]?.remove(); }, [Symbol.iterator]() { return this.options[Symbol.iterator](); } });
element("HTMLOptionElement", "option", "", "disabled defaultSelected=selected", "", "", { get value() { return this.getAttribute("value") ?? this.text; }, set value(text) { this.setAttribute("value", text); }, get text() { return this.textContent.replace(/\s+/g, " ").trim(); }, set text(text) { this.textContent = text; }, get label() { return this.getAttribute("label") ?? this.text; }, set label(text) { this.setAttribute("label", text); },
    get selected() { return native.checked(this); }, set selected(value) { native.checked(this, !!value); }, get index() { let choice = this.parentNode; while (choice && choice.tagName !== "SELECT") choice = choice.parentNode; return choice ? choice.options.indexOf(this) : 0; } });
expose({ Option: function (text = "", value, isDefault, isOn) { const made = document.createElement("option"); made.textContent = text; if (value !== undefined) made.value = value; if (isDefault) made.defaultSelected = true; if (isOn) made.selected = true; return made; } });
element("HTMLOptGroupElement", "optgroup", "label", "disabled"); element("HTMLFieldSetElement", "fieldset", "name", "disabled", "", "", { get elements() { return listLike([...this.querySelectorAll("input,select,textarea,button")]); } }); element("HTMLLegendElement", "legend"); element("HTMLOutputElement", "output", "name", "", "", "", { get value() { return this.textContent; }, set value(text) { this.textContent = text; } });
element("HTMLLabelElement", "label", "htmlFor=for", "", "", "", { get control() { return this.htmlFor ? document.getElementById(this.htmlFor) : this.querySelector("button,input:not([type=hidden]),meter,output,progress,select,textarea"); } });
for (const name of ["input", "textarea", "select", "button", "fieldset", "output", "object"]) copy(protos[name], checkMembers);
for (const name of ["input", "textarea", "select", "button", "option", "label", "fieldset", "legend", "output"]) copy(protos[name], formMember);
copy(protos.input, textMembers); copy(protos.textarea, textMembers);
element("HTMLFormElement", "form", "name method target enctype acceptCharset=accept-charset autocomplete rel", "noValidate", "", "", {
    get action() { return native.resolve(this.getAttribute("action") || location.href); }, set action(value) { this.setAttribute("action", value); },
    get elements() { const list = listLike([...document.querySelectorAll("input,select,textarea,button,fieldset,output")].filter(one => one.form === this && one.type !== "image")); for (const one of list) for (const key of [one.id, one.name]) if (key && !(key in list)) list[key] = one; list.namedItem = name => { const found = list.filter(one => one.name === name || one.id === name); return found.length > 1 ? listLike(found) : found[0] ?? null; }; return list; },
    get length() { return this.elements.length; }, submit() { native.send(this, null); }, requestSubmit(button = null) { if (!this.noValidate && !this.reportValidity()) return; if (fire(this, new SubmitEvent("submit", { bubbles: true, cancelable: true, submitter: button }))) native.send(this, button); },
    reset() { if (simple(this, "reset", true, true)) native.reset(this); }, checkValidity() { return this.elements.filter(one => one.checkValidity && !one.checkValidity()).length === 0; }, reportValidity() { return this.elements.every(one => !one.reportValidity || one.reportValidity()); }, [Symbol.iterator]() { return this.elements[Symbol.iterator](); } });
// form.username is the field of that name.
Object.setPrototypeOf(protos.form, new Proxy(HTMLElement.prototype, { get(target, name, form) { if (typeof name === "string" && !(name in target) && native.isNode(form)) { const found = form.elements.namedItem(name); if (found) return found; } return Reflect.get(target, name, form); } }));

class SVGElement extends Element { get className() { const own = this; return Object.assign(Object.create(SVGAnimatedString.prototype, { baseVal: { get: () => own.getAttribute("class") ?? "", set(text) { own.setAttribute("class", text); } } }), { animVal: own.getAttribute("class") ?? "" }); } get ownerSVGElement() { return this.closest("svg"); } getBBox() { return box(0, 0, 0, 0); } getTotalLength() { return 0; } }
for (const name of ["style", "dataset", "tabIndex", "focus", "blur"]) define(SVGElement.prototype, name, Object.getOwnPropertyDescriptor(HTMLElement.prototype, name));
addHandlers(SVGElement.prototype, handlerNames);
protos["#svg"] = SVGElement.prototype;
class DocumentFragment extends Node { constructor() { return document.createDocumentFragment(); } getElementById(name) { return this.querySelector("#" + CSS.escape(name)); } }
class ShadowRoot extends DocumentFragment { get innerHTML() { return native.writeHtml(this, true); } set innerHTML(html) { this.replaceChildren(native.readHtml(String(html))); } get activeElement() { return null; } get adoptedStyleSheets() { return []; } set adoptedStyleSheets(list) {} getSelection() { return selection; } elementFromPoint() { return null; } }
class SVGAnimatedString {}
for (const name of ["querySelector", "querySelectorAll", "children", "firstElementChild", "lastElementChild", "childElementCount"]) define(DocumentFragment.prototype, name, Object.getOwnPropertyDescriptor(native.element, name));
give(DocumentFragment.prototype, parentMembers);
protos["#text"] = Text.prototype; protos["#comment"] = Comment.prototype; protos["#document-fragment"] = DocumentFragment.prototype; protos["#other"] = plain;
expose({ SVGAnimatedString, Node, Element, HTMLElement, SVGElement, SVGSVGElement: SVGElement, SVGGraphicsElement: SVGElement, CharacterData, Text, Comment, DocumentFragment, ShadowRoot });

class HTMLCollection { constructor() { throw new TypeError("Illegal constructor"); } item(index) { return this[index] ?? null; } namedItem(name) { for (let index = 0; index < this.length; index++) if (this[index].id === name || this[index].getAttribute("name") === name) return this[index]; return null; } }
class NodeList { constructor() { throw new TypeError("Illegal constructor"); } item(index) { return this[index] ?? null; } }
for (const name of ["forEach", "keys", "values", "entries", Symbol.iterator]) define(NodeList.prototype, name, { value: Array.prototype[name], writable: true, configurable: true });
define(HTMLCollection.prototype, Symbol.iterator, { value: Array.prototype[Symbol.iterator], writable: true, configurable: true });
define(HTMLCollection.prototype, "length", Object.getOwnPropertyDescriptor(native.list, "length")); define(NodeList.prototype, "length", Object.getOwnPropertyDescriptor(native.list, "length"));
native.setListKinds(HTMLCollection.prototype, NodeList.prototype);
expose({ HTMLCollection, NodeList });

// MARK: The document

class Document extends Node {
    get documentElement() { return this.firstElementChild; }
    get head() { return native.head(); } get body() { return native.body(); } set body(value) { this.body.replaceWith(value); }
    get title() { return (this.querySelector("title")?.textContent ?? "").replace(/\s+/g, " ").trim(); }
    set title(text) { let found = this.querySelector("title"); if (!found) this.head.appendChild(found = this.createElement("title")); found.textContent = text; native.retitle(); }
    get URL() { return location.href; } get documentURI() { return location.href; } get baseURI() { return native.resolve("") ?? location.href; } get referrer() { return native.referrer ?? ""; } get domain() { return location.hostname; } set domain(value) {}
    get location() { return location; } set location(address) { location.href = address; } get defaultView() { return window; } get readyState() { return state; } get compatMode() { return "CSS1Compat"; } get characterSet() { return "UTF-8"; } get charset() { return "UTF-8"; } get contentType() { return "text/html"; }
    get cookie() { return native.cookies(); } set cookie(line) { native.takeCookie(String(line)); }
    get doctype() { return { name: "html", publicId: "", systemId: "", nodeType: 10 }; } get hidden() { return false; } get visibilityState() { return "visible"; } get designMode() { return "off"; } get dir() { return this.documentElement.dir; }
    get activeElement() { return native.focused() ?? this.body; } hasFocus() { return true; } get scrollingElement() { return this.documentElement; } get fullscreenElement() { return null; } get fullscreenEnabled() { return false; } get pointerLockElement() { return null; }
    get currentScript() { return native.currentScript(); } get styleSheets() { return listLike([...this.querySelectorAll("style,link[rel~=stylesheet]")].map(one => one.sheet).filter(Boolean)); } get adoptedStyleSheets() { return adopted; } set adoptedStyleSheets(list) { adopted = [...list]; for (const sheet of adopted) if (!sheet.ownerNode) { sheet.ownerNode = this.head.appendChild(this.createElement("style")); sheet.renew(); } }
    get forms() { return this.getElementsByTagName("form"); } get images() { return this.getElementsByTagName("img"); } get scripts() { return this.getElementsByTagName("script"); } get links() { return this.querySelectorAll("a[href],area[href]"); } get anchors() { return this.querySelectorAll("a[name]"); } get embeds() { return this.getElementsByTagName("embed"); } get all() { return this.getElementsByTagName("*"); }
    get implementation() { return { hasFeature: () => true, createHTMLDocument: title => partDocument("<title>" + (title ?? "") + "</title>"), createDocument: () => partDocument("") }; }
    get fonts() { return { ready: Promise.resolve(), status: "loaded", load: () => Promise.resolve([]), check: () => true, add() {}, addEventListener() {}, forEach() {}, size: 0 }; }
    createElement(name, options) { name = small(name); const kind = definitions.get(name); return kind ? new kind.maker() : native.createElement(name); }
    createElementNS(space, name) { const made = native.createElement(space === "http://www.w3.org/2000/svg" ? String(name) : small(name)); if (space === "http://www.w3.org/2000/svg") native.makeSvg(made); return made; }
    createTextNode(text) { return native.createText(String(text)); } createComment(text) { return native.createComment(String(text)); } createDocumentFragment() { return native.createFragment(); } createAttribute(name) { return new Attr(null, small(name)); } createCDATASection(text) { return this.createTextNode(text); }
    createEvent(kind) { const found = { mouseevents: MouseEvent, mouseevent: MouseEvent, uievents: UIEvent, uievent: UIEvent, customevent: CustomEvent, keyboardevent: KeyboardEvent }[small(kind)] ?? Event; return new found(""); }
    createRange() { return new Range(); } createTreeWalker(root, shows, filter) { return new TreeWalker(root, shows, filter); } createNodeIterator(root, shows, filter) { return new TreeWalker(root, shows, filter, true); }
    importNode(node, isDeep) { return node.cloneNode(isDeep); } adoptNode(node) { node.parentNode?.removeChild(node); return node; }
    getElementById(name) { return native.byIdentity(String(name)); } getElementsByName(name) { return this.querySelectorAll('[name="' + CSS.escape(name) + '"]'); }
    write(...texts) { native.write(texts.join("")); } writeln(...texts) { native.write(texts.join("") + "\n"); } open() { return this; } close() {}
    execCommand() { return false; } queryCommandSupported() { return false; } queryCommandEnabled() { return false; } queryCommandState() { return false; } get lastModified() { return new Date().toLocaleString(); } get plugins() { return listLike([]); } get inputEncoding() { return "UTF-8"; } hasStorageAccess() { return Promise.resolve(true); } requestStorageAccess() { return Promise.resolve(); } getAnimations() { return []; } exitPointerLock() {} getSelection() { return selection; } elementFromPoint(x, y) { return native.at(x, y); } elementsFromPoint(x, y) { const list = []; for (let node = native.at(x, y); node; node = node.parentElement) list.push(node); return list; }
    exitFullscreen() { return Promise.resolve(); } evaluate() { fail("NotSupportedError", "There is no XPath here"); }
}
for (const name of ["querySelector", "querySelectorAll", "getElementsByTagName", "getElementsByClassName", "children", "firstElementChild", "lastElementChild", "childElementCount"]) define(Document.prototype, name, Object.getOwnPropertyDescriptor(native.element, name));
give(Document.prototype, { getElementsByTagNameNS(space, name) { return this.getElementsByTagName(name); } }); give(Element.prototype, { getElementsByTagNameNS(space, name) { return this.getElementsByTagName(name); } });
give(Document.prototype, parentMembers); addHandlers(Document.prototype, handlerNames);
let state = "loading", adopted = [];
const document = native.document;
Object.setPrototypeOf(document, Document.prototype);
expose({ Document, HTMLDocument: Document });

// A page that is only read, not shown.
const partDocument = html => {
    const part = native.readHtml(html), root = document.createElement("html"), head = root.appendChild(document.createElement("head")), body = root.appendChild(document.createElement("body"));
    for (const node of [...part.childNodes]) (/^(TITLE|META|LINK|BASE|STYLE)$/.test(node.nodeName) && !body.childNodes.length ? head : body).appendChild(node);
    return { documentElement: root, head, body, nodeType: 9, get title() { return head.querySelector("title")?.textContent ?? ""; }, defaultView: null, location: null, readyState: "complete", implementation: document.implementation,
        querySelector: text => root.matches(text) ? root : root.querySelector(text), querySelectorAll: text => root.querySelectorAll(text), getElementById: name => root.querySelector("#" + CSS.escape(name)), getElementsByTagName: name => small(name) === "html" ? [root] : root.getElementsByTagName(name), getElementsByClassName: name => root.getElementsByClassName(name),
        createElement: name => document.createElement(name), createTextNode: text => document.createTextNode(text), createDocumentFragment: () => document.createDocumentFragment(), createComment: text => document.createComment(text), importNode: (node, isDeep) => node.cloneNode(isDeep), adoptNode: node => node };
};
class DOMParser { parseFromString(text, kind) { return partDocument(String(text)); } }
class XMLSerializer { serializeToString(node) { return node.outerHTML ?? node.documentElement?.outerHTML ?? node.data ?? ""; } }
const NodeFilter = { SHOW_ALL: 0xFFFFFFFF, SHOW_ELEMENT: 1, SHOW_TEXT: 4, SHOW_COMMENT: 128, FILTER_ACCEPT: 1, FILTER_REJECT: 2, FILTER_SKIP: 3 };
class TreeWalker {
    constructor(root, shows = 0xFFFFFFFF, filter = null, givesRoot = false) { this.root = this.currentNode = root; this.whatToShow = shows; this.filter = filter; this.givesRoot = givesRoot; }
    judge(node) { return this.whatToShow >>> node.nodeType - 1 & 1 ? this.filter ? (typeof this.filter === "function" ? this.filter(node) : this.filter.acceptNode(node)) : 1 : 3; }
    after(node, isSkipping) { if (node.firstChild && !isSkipping) return node.firstChild; while (node && node !== this.root) { if (node.nextSibling) return node.nextSibling; node = node.parentNode; } return null; }
    nextNode() { if (this.givesRoot) { this.givesRoot = false; if (this.judge(this.root) === 1) return this.root; } let judged = 1; for (let node = this.after(this.currentNode); node; node = this.after(node, judged === 2)) if ((judged = this.judge(node)) === 1) return this.currentNode = node; return null; }
    previousNode() { for (let node = this.currentNode; node && node !== this.root;) { if (node.previousSibling) { node = node.previousSibling; while (node.lastChild) node = node.lastChild; } else node = node.parentNode; if (node && this.judge(node) === 1) return this.currentNode = node; } return null; }
    parentNode() { for (let node = this.currentNode; node && node !== this.root;) { node = node.parentNode; if (node && this.judge(node) === 1) return this.currentNode = node; } return null; }
    child(start, step) { for (let node = this.currentNode[start]; node; node = node[step]) if (this.judge(node) === 1) return this.currentNode = node; return null; }
    firstChild() { return this.child("firstChild", "nextSibling"); } lastChild() { return this.child("lastChild", "previousSibling"); } nextSibling() { return this.child("nextSibling", "nextSibling"); } previousSibling() { return this.child("previousSibling", "previousSibling"); } detach() {}
}
class Range {
    constructor() { this.startContainer = this.endContainer = document; this.startOffset = this.endOffset = 0; }
    get collapsed() { return this.startContainer === this.endContainer && this.startOffset === this.endOffset; } get commonAncestorContainer() { let node = this.startContainer; while (node && !node.contains(this.endContainer)) node = node.parentNode; return node; }
    setStart(node, offset) { this.startContainer = node; this.startOffset = offset; } setEnd(node, offset) { this.endContainer = node; this.endOffset = offset; } collapse(isStart) { if (isStart) this.setEnd(this.startContainer, this.startOffset); else this.setStart(this.endContainer, this.endOffset); }
    selectNode(node) { const place = [...node.parentNode.childNodes].indexOf(node); this.setStart(node.parentNode, place); this.setEnd(node.parentNode, place + 1); } selectNodeContents(node) { this.setStart(node, 0); this.setEnd(node, node.childNodes.length || node.length || 0); }
    setStartBefore(node) { this.setStart(node.parentNode, [...node.parentNode.childNodes].indexOf(node)); } setStartAfter(node) { this.setStart(node.parentNode, [...node.parentNode.childNodes].indexOf(node) + 1); } setEndBefore(node) { this.setEnd(node.parentNode, [...node.parentNode.childNodes].indexOf(node)); } setEndAfter(node) { this.setEnd(node.parentNode, [...node.parentNode.childNodes].indexOf(node) + 1); }
    createContextualFragment(html) { return native.readHtml(String(html), true); } inside() { return this.startContainer === this.endContainer && this.startContainer.nodeType !== 3 ? [...this.startContainer.childNodes].slice(this.startOffset, this.endOffset) : []; }
    deleteContents() { for (const node of this.inside()) node.remove(); this.endOffset = this.startOffset; } extractContents() { const part = document.createDocumentFragment(); part.append(...this.inside()); this.endOffset = this.startOffset; return part; } cloneContents() { const part = document.createDocumentFragment(); part.append(...this.inside().map(node => node.cloneNode(true))); return part; }
    insertNode(node) { if (this.startContainer.nodeType === 3) this.startContainer.parentNode.insertBefore(node, this.startOffset ? this.startContainer.nextSibling : this.startContainer); else this.startContainer.insertBefore(node, this.startContainer.childNodes[this.startOffset] ?? null); }
    getBoundingClientRect() { const node = this.startContainer.nodeType === 3 ? this.startContainer.parentNode : this.startContainer; return node.getBoundingClientRect?.() ?? box(0, 0, 0, 0); } getClientRects() { return [this.getBoundingClientRect()]; } cloneRange() { const made = new Range(); Object.assign(made, this); return made; } detach() {} intersectsNode() { return false; } surroundContents(node) { node.append(this.extractContents()); this.insertNode(node); } compareBoundaryPoints() { return 0; } toString() { return this.inside().map(node => node.textContent).join(""); }
}
const selection = { rangeCount: 0, isCollapsed: true, anchorNode: null, focusNode: null, anchorOffset: 0, focusOffset: 0, type: "None", removeAllRanges() {}, empty() {}, addRange() {}, getRangeAt() { return new Range(); }, collapse() {}, selectAllChildren() {}, toString: () => native.selectedText() };
expose({ DOMParser, XMLSerializer, NodeFilter, TreeWalker, NodeIterator: TreeWalker, Range, Selection: class Selection {} });

// MARK: Who watches the document

const observers = new Set();
class MutationObserver {
    constructor(call) { this.call = call; this.targets = []; this.records = []; }
    observe(target, options) { const uses = { ...options }; if (uses.attributes === undefined && (uses.attributeFilter || uses.attributeOldValue)) uses.attributes = true; if (uses.characterData === undefined && uses.characterDataOldValue) uses.characterData = true; this.targets = this.targets.filter(one => one.target !== target); this.targets.push({ target, uses }); observers.add(this); native.watch(true); }
    disconnect() { this.targets = []; this.records = []; observers.delete(this); if (!observers.size && !definitions.size) native.watch(false); }
    takeRecords() { const list = this.records; this.records = []; return list; }
}
let hasQueuedRecords = false;
const deliver = () => { hasQueuedRecords = false; for (const one of [...observers]) { const list = one.takeRecords(); if (list.length) try { one.call.call(one, list, one); } catch (problem) { report(problem); } } };
const lifeOf = (node, isComing) => { // of elements that pages have made themselves
    if (node.nodeType !== 1 && node.nodeType !== 11) return;
    const list = definitions.size ? [node, ...node.querySelectorAll("*")] : [];
    for (const one of list) {
        const kind = one.nodeType === 1 && definitions.get(one.localName);
        if (!kind) continue;
        if (!kind.isInstance(one)) { if (isComing) upgrade(one, kind); } else try { if (isComing) one.connectedCallback?.(); else one.disconnectedCallback?.(); } catch (problem) { report(problem); }
    }
};
const upgrade = (node, kind) => {
    try { upgrading = node; new kind.maker(); upgrading = null; for (const name of kind.watched) if (node.hasAttribute(name)) node.attributeChangedCallback?.(name, null, node.getAttribute(name), null); if (node.isConnected) node.connectedCallback?.(); } catch (problem) { upgrading = null; report(problem); }
};
native.setWatcher((type, target, node, isAdded, previousSibling, nextSibling, name, oldValue) => {
    if (type === "childList" && definitions.size && target.isConnected) lifeOf(node, isAdded);
    if (type === "attributes" && definitions.size) { const kind = definitions.get(target.localName); if (kind?.watched.includes(name) && kind.isInstance(target)) try { target.attributeChangedCallback?.(name, oldValue, target.getAttribute(name), null); } catch (problem) { report(problem); } }
    for (const one of observers) {
        const found = one.targets.find(({ target: root, uses }) => uses[type] && (root === target || uses.subtree && root.contains(target)) && !(name && uses.attributeFilter && !uses.attributeFilter.includes(name)));
        if (!found) continue;
        const keeps = found.uses[type === "attributes" ? "attributeOldValue" : "characterDataOldValue"];
        one.records.push({ type, target, addedNodes: isAdded && node ? listLike([node]) : listLike([]), removedNodes: !isAdded && node ? listLike([node]) : listLike([]), previousSibling, nextSibling, attributeName: name ?? null, attributeNamespace: null, oldValue: keeps ? oldValue : null });
        if (!hasQueuedRecords) { hasQueuedRecords = true; queueMicrotask(deliver); }
    }
});
const waiting = new Map(), customElements = {
    define(name, maker) {
        if (definitions.has(name)) fail("NotSupportedError", "There is an element " + name + " already");
        const kind = { maker, watched: maker.observedAttributes ?? [], isInstance: node => node instanceof maker };
        definitions.set(name, kind); definedClasses.set(maker, name); native.watch(true);
        for (const node of document.querySelectorAll(name)) upgrade(node, kind);
        waiting.get(name)?.yes(maker);
    },
    get(name) { return definitions.get(name)?.maker; }, getName(maker) { return definedClasses.get(maker) ?? null; }, upgrade(root) { for (const node of [root, ...root.querySelectorAll?.("*") ?? []]) { const kind = definitions.get(node.localName); if (kind && !kind.isInstance(node)) upgrade(node, kind); } },
    whenDefined(name) { if (definitions.has(name)) return Promise.resolve(definitions.get(name).maker); if (!waiting.has(name)) { const one = {}; one.promise = new Promise(yes => { one.yes = yes; }); waiting.set(name, one); } return waiting.get(name).promise; }
};
expose({ MutationObserver, WebKitMutationObserver: MutationObserver, customElements });

// Those that look at where things are: again whenever the page was laid out or scrolled.
const lookers = new Set();
class IntersectionObserver {
    constructor(call, options = {}) { this.call = call; this.root = options.root ?? null; this.rootMargin = options.rootMargin ?? "0px"; this.thresholds = [options.threshold ?? 0].flat(); this.seen = new Map(); this.margins = this.rootMargin.split(/\s+/).map(text => text.endsWith("%") ? parseFloat(text) / 100 * window.innerHeight : parseFloat(text) || 0); }
    observe(target) { if (!native.isNode(target)) throw new TypeError("It needs an element, not " + target); if (this.seen.has(target)) return; this.seen.set(target, -1); lookers.add(this); native.look(); } unobserve(target) { this.seen.delete(target); } disconnect() { this.seen.clear(); lookers.delete(this); } takeRecords() { return []; }
    look() {
        const list = [], above = this.margins[0] ?? 0, below = this.margins[2] ?? above, height = window.innerHeight, width = window.innerWidth;
        for (const [target, before] of this.seen) {
            const own = target.getBoundingClientRect(), top = Math.max(own.top, -above), bottom = Math.min(own.bottom, height + below), left = Math.max(own.left, 0), right = Math.min(own.right, width);
            const isShown = native.box(target)[7] && bottom >= top && right >= left, area = own.width * own.height, ratio = isShown ? area ? Math.max(0, bottom - top) * Math.max(0, right - left) / area : 1 : 0;
            const step = isShown ? 1 + this.thresholds.filter(one => ratio >= one).length : 0;
            if (step === before) continue;
            this.seen.set(target, step);
            list.push({ target, isIntersecting: !!isShown && ratio >= Math.min(...this.thresholds), intersectionRatio: ratio, boundingClientRect: own, intersectionRect: isShown ? box(left, top, right - left, bottom - top) : box(0, 0, 0, 0), rootBounds: box(0, -above, width, height + above + below), time: performance.now() });
        }
        if (list.length) try { this.call.call(this, list, this); } catch (problem) { report(problem); }
    }
}
class ResizeObserver {
    constructor(call) { this.call = call; this.seen = new Map(); }
    observe(target) { if (!native.isNode(target)) throw new TypeError("It needs an element"); if (!this.seen.has(target)) { this.seen.set(target, ""); lookers.add(this); native.look(); } } unobserve(target) { this.seen.delete(target); } disconnect() { this.seen.clear(); lookers.delete(this); }
    look() {
        const list = [];
        for (const [target, before] of this.seen) { const own = native.box(target), width = own[4] ?? own[2], height = own[5] ?? own[3], size = width + " " + height; if (size === before) continue; this.seen.set(target, size); const sizes = [{ inlineSize: width, blockSize: height }]; list.push({ target, contentRect: box(0, 0, width, height), borderBoxSize: [{ inlineSize: own[2], blockSize: own[3] }], contentBoxSize: sizes, devicePixelContentBoxSize: sizes }); }
        if (list.length) try { this.call.call(this, list, this); } catch (problem) { report(problem); }
    }
}
expose({ IntersectionObserver, ResizeObserver, IntersectionObserverEntry: class IntersectionObserverEntry { get isIntersecting() { return false; } get intersectionRatio() { return 0; } }, PerformanceObserver: class PerformanceObserver { observe() {} disconnect() {} takeRecords() { return []; } static supportedEntryTypes = []; } });

// MARK: Addresses

const encodePart = (text, plain) => encodeURIComponent(text).replace(/%20/g, "+").replace(/[!'()~]/g, letter => "%" + letter.charCodeAt(0).toString(16).toUpperCase());
const decodePart = text => { text = text.replace(/\+/g, " "); try { return decodeURIComponent(text); } catch { return unescape(text); } };
class URLSearchParams {
    constructor(from = "") {
        const list = [];
        if (typeof from === "string" || from instanceof String) for (const part of from.replace(/^\?/, "").split("&")) { if (!part) continue; const mark = part.indexOf("="); list.push(mark < 0 ? [decodePart(part), ""] : [decodePart(part.slice(0, mark)), decodePart(part.slice(mark + 1))]); }
        else if (from && typeof from[Symbol.iterator] === "function") for (const [name, value] of from) list.push([String(name), String(value)]); else if (from) for (const name of Object.keys(from)) list.push([name, String(from[name])]);
        define(this, hidden, { value: { list, tell: null } });
    }
    get size() { return this[hidden].list.length; } append(name, value) { this[hidden].list.push([String(name), String(value)]); this[hidden].tell?.(); } get(name) { return this[hidden].list.find(one => one[0] === String(name))?.[1] ?? null; } getAll(name) { return this[hidden].list.filter(one => one[0] === String(name)).map(one => one[1]); } has(name) { return this[hidden].list.some(one => one[0] === String(name)); }
    delete(name) { const { list } = this[hidden]; for (let index = list.length - 1; index >= 0; index--) if (list[index][0] === String(name)) list.splice(index, 1); this[hidden].tell?.(); }
    set(name, value) { const { list } = this[hidden], place = list.findIndex(one => one[0] === String(name)); if (place < 0) list.push([String(name), String(value)]); else { for (let index = list.length - 1; index > place; index--) if (list[index][0] === String(name)) list.splice(index, 1); list[place][1] = String(value); } this[hidden].tell?.(); }
    sort() { this[hidden].list.sort((one, other) => one[0] < other[0] ? -1 : one[0] > other[0] ? 1 : 0); this[hidden].tell?.(); } forEach(call, self) { for (const [name, value] of this[hidden].list) call.call(self, value, name, this); }
    toString() { return this[hidden].list.map(([name, value]) => encodePart(name) + "=" + encodePart(value)).join("&"); }
    keys() { return this[hidden].list.map(one => one[0])[Symbol.iterator](); } values() { return this[hidden].list.map(one => one[1])[Symbol.iterator](); } entries() { return this[hidden].list.map(one => [...one])[Symbol.iterator](); } [Symbol.iterator]() { return this.entries(); }
}
const usualPorts = { "http:": "80", "https:": "443", "ws:": "80", "wss:": "443", "ftp:": "21" };
const encodeSome = (text, more) => text.replace(/[^\x21-\x7e]|["<>`]/gu, letter => encodeURIComponent(letter)).replace(more, letter => "%" + letter.charCodeAt(0).toString(16).toUpperCase());
const splitAddress = text => { const found = /^([a-z][a-z0-9+.-]*:)(?:\/\/(?:([^/?#@]*)@)?([^/?#]*))?([^?#]*)(\?[^#]*)?(#[^]*)?$/i.exec(text); return found; };
class URL {
    constructor(address, base) {
        address = String(address).trim();
        const whole = base === undefined ? splitAddress(address) ? native.resolve(address, address) : null : native.resolve(address, new URL(base).href), found = whole && splitAddress(whole);
        if (!found) throw new TypeError("Invalid URL: " + address);
        const [, scheme, user = "", place = "", path, search = "", hash = ""] = found, isWeb = scheme in usualPorts, port = /:(\d*)$/.exec(place);
        const parts = { protocol: scheme, username: user.split(":")[0], password: user.split(":").slice(1).join(":"), hostname: small(port ? place.slice(0, port.index) : place), port: port && port[1] !== usualPorts[scheme] ? port[1] : "", pathname: encodeSome(isWeb && !path ? "/" : path, /[{}]/g), search: search === "?" ? "" : encodeSome(search, /'/g), hash: hash === "#" ? "" : encodeSome(hash, /[]/g), hasPlace: isWeb || scheme === "file:" || /^[a-z0-9+.-]+:\/\//i.test(whole) };
        if (isWeb && (!parts.hostname || /[\s<>^|%]/.test(parts.hostname))) throw new TypeError("Invalid URL: " + address);
        define(this, hidden, { value: parts });
    }
    static canParse(address, base) { try { new URL(address, base); return true; } catch { return false; } } static parse(address, base) { try { return new URL(address, base); } catch { return null; } } static createObjectURL(blob) { const name = "blob:" + location.origin + "/" + crypto.randomUUID(); blobs.set(name, blob); return name; } static revokeObjectURL(name) { blobs.delete(name); }
    get protocol() { return this[hidden].protocol; } set protocol(text) { this[hidden].protocol = small(text).replace(/:.*$/, "") + ":"; }
    get host() { const { hostname, port } = this[hidden]; return hostname + (port ? ":" + port : ""); } set host(text) { const [name, port = ""] = String(text).split(":"); this[hidden].hostname = small(name); this.port = port; }
    get href() { const one = this[hidden]; return one.protocol + (one.hasPlace ? "//" + (one.username ? one.username + (one.password ? ":" + one.password : "") + "@" : "") + this.host : "") + one.pathname + one.search + one.hash; } set href(text) { Object.assign(this[hidden], new URL(text)[hidden]); this[hidden].params?.[hidden].list.splice(0, Infinity, ...new URLSearchParams(this.search)); }
    get origin() { return this.protocol in usualPorts ? this.protocol + "//" + this.host : this.protocol === "blob:" ? new URL(this.pathname).origin : "null"; }
    get port() { return this[hidden].port; } set port(value) { value = String(value); this[hidden].port = value === usualPorts[this.protocol] ? "" : value.replace(/\D.*$/, ""); } get pathname() { return this[hidden].pathname; } set pathname(text) { text = String(text); this[hidden].pathname = encodeSome((text[0] === "/" ? "" : "/") + text, /[?#{}]/g); }
    get search() { return this[hidden].search; } set search(text) { text = String(text).replace(/^\?/, ""); this[hidden].search = text ? "?" + encodeSome(text, /['#]/g) : ""; if (this[hidden].params) this[hidden].params[hidden].list.splice(0, Infinity, ...new URLSearchParams(text)); } get hash() { return this[hidden].hash; } set hash(text) { text = String(text).replace(/^#/, ""); this[hidden].hash = text ? "#" + encodeSome(text, /[]/g) : ""; }
    get searchParams() { const own = this[hidden]; if (!own.params) { own.params = new URLSearchParams(own.search); own.params[hidden].tell = () => { const text = own.params.toString(); own.search = text ? "?" + text : ""; }; } return own.params; }
    toString() { return this.href; } toJSON() { return this.href; }
}
for (const name of ["hostname", "username", "password"]) define(URL.prototype, name, { configurable: true, get() { return this[hidden][name]; }, set(text) { this[hidden][name] = String(text); } });
for (const [name, member] of Object.entries(Object.getOwnPropertyDescriptors(URL.prototype))) if (name !== "constructor") define(URL.prototype, name, { ...member, enumerable: true });
const blobs = new Map();
expose({ URL, URLSearchParams, webkitURL: URL });

const location = {
    assign(address) { native.lead(resolved(address), false); }, replace(address) { native.lead(resolved(address), true); }, reload() { native.move(0); }, toString() { return this.href; }, get ancestorOrigins() { return []; }, get origin() { return new URL(native.address()).origin; },
    get href() { return native.address(); }, set href(address) { this.assign(address); }
};
const resolved = address => native.resolve(String(address)) ?? fail("SyntaxError", "It is not an address: " + address);
for (const part of ["protocol", "host", "hostname", "port", "pathname", "search", "hash"]) define(location, part, { enumerable: true, get: () => new URL(native.address())[part], set(value) { const url = new URL(native.address()); url[part] = value; if (url.href !== native.address()) native.lead(url.href, false); } });
define(window, "location", { get: () => location, set: address => { location.href = address; }, enumerable: true });
let historyState = null;
const states = new Map(), history = {
    get length() { return native.visitCount(); }, get state() { return historyState; }, scrollRestoration: "auto", back() { native.move(-1); }, forward() { native.move(1); }, go(steps = 0) { native.move(steps | 0); },
    pushState(value, title, address) { visitAs(value, address, false); }, replaceState(value, title, address) { visitAs(value, address, true); }
};
const visitAs = (value, address, isInstead) => { const target = address == null ? location.href : resolved(address); if (new URL(target).origin !== location.origin) fail("SecurityError", "That is another site"); states.set(location.href, historyState); historyState = value === undefined ? null : structuredClone(value); states.set(target, historyState); native.visit(target, isInstead); };
expose({ history, History: class History {}, Location: class Location {} });

// MARK: Time

let timerCount = 0, frames = [];
const timers = new Map();
const startTimer = (call, pause, isRepeated, values) => { const number = ++timerCount; pause = Math.max(isRepeated ? 4 : 0, +pause || 0); timers.set(number, { call, pause, isRepeated, values, moment: performance.now() + pause }); return number; };
expose({
    setTimeout: (call, pause, ...values) => startTimer(call, pause, false, values), setInterval: (call, pause, ...values) => startTimer(call, pause, true, values), clearTimeout(number) { timers.delete(+number); }, clearInterval(number) { timers.delete(+number); },
    requestAnimationFrame(call) { frames.push({ number: ++timerCount, call }); return timerCount; }, cancelAnimationFrame(number) { frames = frames.filter(one => one.number !== number); },
    requestIdleCallback: (call, options) => startTimer(() => call({ didTimeout: false, timeRemaining: () => 20 }), 1, false, []), cancelIdleCallback(number) { timers.delete(number); }, queueMicrotask: call => { Promise.resolve().then(() => { try { call(); } catch (problem) { report(problem); } }); },
    structuredClone: value => cloned(value, new Map())
});
const cloned = (value, seen) => {
    if (typeof value === "function" || typeof value === "symbol") fail("DataCloneError", "That cannot be copied");
    if (typeof value !== "object" || value === null) return value;
    if (seen.has(value)) return seen.get(value);
    if (value instanceof Date) return new Date(value); if (value instanceof RegExp) return new RegExp(value); if (value instanceof ArrayBuffer) return value.slice(0); if (ArrayBuffer.isView(value)) return value.slice ? value.slice() : new DataView(value.buffer.slice(0));
    if (value instanceof Node) fail("DataCloneError", "An element cannot be copied");
    const made = value instanceof Map ? new Map() : value instanceof Set ? new Set() : Array.isArray(value) ? new Array(value.length) : value instanceof Error ? Object.assign(new value.constructor(value.message), {}) : {};
    seen.set(value, made);
    if (value instanceof Map) for (const [key, one] of value) made.set(cloned(key, seen), cloned(one, seen)); else if (value instanceof Set) for (const one of value) made.add(cloned(one, seen)); else for (const key of Object.keys(value)) made[key] = cloned(value[key], seen);
    return made;
};
let lastFrame = 0;
native.setClock(() => { // does one thing that is due; how long until the next, or -1
    const now = performance.now();
    if (frames.length && now - lastFrame >= 16) { lastFrame = now; const list = frames; frames = []; for (const one of list) try { one.call.call(window, now); } catch (problem) { report(problem); } return 0; }
    let next = null, nextNumber = 0;
    for (const [number, one] of timers) if (!next || one.moment < next.moment) { next = one; nextNumber = number; }
    if (next && next.moment <= now) {
        if (next.isRepeated) next.moment = Math.max(now, next.moment + next.pause); else timers.delete(nextNumber);
        try { if (typeof next.call === "function") next.call.apply(window, next.values); else (0, eval)(String(next.call)); } catch (problem) { report(problem); }
        return 0;
    }
    return Math.min(next ? Math.ceil(next.moment - now) : Infinity, frames.length ? Math.ceil(16 - (now - lastFrame)) : Infinity);
});

// MARK: Requests

class Headers {
    constructor(from) { define(this, hidden, { value: new Map() }); if (from) for (const [name, value] of from[Symbol.iterator] ? from : Object.entries(from)) this.append(name, value); }
    append(name, value) { name = small(name); const old = this[hidden].get(name); this[hidden].set(name, old === undefined ? String(value).trim() : old + ", " + String(value).trim()); } set(name, value) { this[hidden].set(small(name), String(value).trim()); } get(name) { return this[hidden].get(small(name)) ?? null; } has(name) { return this[hidden].has(small(name)); } delete(name) { this[hidden].delete(small(name)); }
    forEach(call, self) { for (const [name, value] of this) call.call(self, value, name, this); } *[Symbol.iterator]() { for (const name of [...this[hidden].keys()].sort()) yield [name, this[hidden].get(name)]; } entries() { return this[Symbol.iterator](); } *keys() { for (const [name] of this) yield name; } *values() { for (const [, value] of this) yield value; } getSetCookie() { return []; }
}
class Blob {
    constructor(parts = [], options = {}) { const list = [...parts].map(part => part instanceof Blob ? part[hidden] : part instanceof ArrayBuffer ? new Uint8Array(part) : ArrayBuffer.isView(part) ? new Uint8Array(part.buffer, part.byteOffset, part.byteLength) : new TextEncoder().encode(String(part))), bytes = new Uint8Array(list.reduce((sum, one) => sum + one.length, 0)); let place = 0; for (const one of list) { bytes.set(one, place); place += one.length; } define(this, hidden, { value: bytes }); this.type = small(options.type ?? ""); }
    get size() { return this[hidden].length; } text() { return Promise.resolve(new TextDecoder().decode(this[hidden])); } arrayBuffer() { return Promise.resolve(this[hidden].slice().buffer); } slice(start, end, type) { return new Blob([this[hidden].slice(start, end)], { type }); }
}
class File extends Blob { constructor(parts, name, options = {}) { super(parts, options); this.name = name; this.lastModified = options.lastModified ?? Date.now(); } }
class FileReader extends EventTarget { result = null; readyState = 0; error = null; read(blob, make) { this.readyState = 1; setTimeout(() => { this.result = make(blob[hidden]); this.readyState = 2; simple(this, "load"); simple(this, "loadend"); }, 0); } readAsText(blob) { this.read(blob, bytes => new TextDecoder().decode(bytes)); } readAsArrayBuffer(blob) { this.read(blob, bytes => bytes.slice().buffer); } readAsDataURL(blob) { this.read(blob, bytes => "data:" + (blob.type || "application/octet-stream") + ";base64," + btoa(Array.from(bytes, one => String.fromCharCode(one)).join(""))); } abort() {} }
addHandlers(FileReader.prototype, ["load", "loadend", "error", "progress", "abort", "loadstart"]);
class FormData {
    constructor(form, button) { define(this, hidden, { value: [] }); if (form) for (const one of form.elements) { if (!one.name || one.disabled || /^(submit|button|reset|image)$/.test(one.type) && one !== button || /^(checkbox|radio)$/.test(one.type) && !one.checked || one.tagName === "FIELDSET") continue; if (one.tagName === "SELECT") for (const option of one.selectedOptions) this.append(one.name, option.value); else this.append(one.name, one.value); } }
    append(name, value, file) { this[hidden].push([String(name), value instanceof Blob ? value instanceof File && !file ? value : new File([value], file ?? "blob", { type: value.type }) : String(value)]); } delete(name) { const rest = this[hidden].filter(one => one[0] !== name); this[hidden].splice(0, Infinity, ...rest); } get(name) { return this[hidden].find(one => one[0] === name)?.[1] ?? null; } getAll(name) { return this[hidden].filter(one => one[0] === name).map(one => one[1]); } has(name) { return this[hidden].some(one => one[0] === name); }
    set(name, value, file) { const place = this[hidden].findIndex(one => one[0] === name); this.append(name, value, file); if (place < 0) return; const made = this[hidden].pop(), list = this[hidden].filter((one, index) => index <= place || one[0] !== name); list[place] = made; this[hidden].splice(0, Infinity, ...list); } forEach(call, self) { for (const [name, value] of this[hidden]) call.call(self, value, name, this); } entries() { return this[hidden].map(one => [...one])[Symbol.iterator](); } [Symbol.iterator]() { return this.entries(); } keys() { return this[hidden].map(one => one[0])[Symbol.iterator](); } values() { return this[hidden].map(one => one[1])[Symbol.iterator](); }
}
// What is sent, and what kind it is.
const bodyOf = body => {
    if (body == null) return [null, null];
    if (body instanceof URLSearchParams) return [body.toString(), "application/x-www-form-urlencoded;charset=UTF-8"];
    if (body instanceof Blob) return [body[hidden], body.type || null];
    if (body instanceof ArrayBuffer) return [new Uint8Array(body), null]; if (ArrayBuffer.isView(body)) return [new Uint8Array(body.buffer, body.byteOffset, body.byteLength), null];
    if (body instanceof FormData) {
        const border = "----X51Form" + Math.random().toString(36).slice(2), quoted = text => text.replace(/"/g, "%22").replace(/\r?\n/g, "%0D%0A"), parts = [];
        for (const [name, value] of body) parts.push("--" + border + "\r\nContent-Disposition: form-data; name=\"" + quoted(name) + "\"" + (value instanceof File ? "; filename=\"" + quoted(value.name) + "\"\r\nContent-Type: " + (value.type || "application/octet-stream") : "") + "\r\n\r\n", value, "\r\n");
        return [new Blob([...parts, "--" + border + "--\r\n"])[hidden], "multipart/form-data; boundary=" + border];
    }
    return [String(body), "text/plain;charset=UTF-8"];
};
const forbidden = /^(accept-(charset|encoding)|access-control-.*|connection|content-length|cookie2?|date|dnt|expect|host|keep-alive|origin|referer|te|trailer|transfer-encoding|upgrade|via|user-agent|proxy-.*|sec-.*)$/;
const pending = new Map();
let requestCount = 0;
// Asks a server. `done(status, address, headers, bytes)` has a status below 0 when nothing came.
const ask = (method, address, headers, body, { isOpen = false, credentials = "same-origin", mode = "cors" } = {}, done) => {
    const number = ++requestCount, url = new URL(address, document.baseURI);
    pending.set(number, done);
    if (url.protocol === "blob:" || url.protocol === "data:") {
        setTimeout(() => {
            if (!pending.delete(number)) return;
            if (url.protocol === "blob:") { const blob = blobs.get(address); if (blob) done(200, address, "content-type: " + blob.type + "\r\n", blob[hidden]); else done(-1, address, "", null); return; }
            const comma = address.indexOf(","), kind = address.slice(5, comma), text = address.slice(comma + 1);
            const bytes = /;base64$/i.test(kind) ? Uint8Array.from(atob(decodeURIComponent(text)), letter => letter.charCodeAt(0)) : new TextEncoder().encode(decodePart(text.replace(/\+/g, "%2B")));
            done(200, address, "content-type: " + (kind.replace(/;base64$/i, "") || "text/plain") + "\r\n", bytes);
        }, 0);
        return number;
    }
    const isSame = url.origin === location.origin;
    if (!isSame && mode === "same-origin") { setTimeout(() => { if (pending.delete(number)) done(-1, address, "", null); }, 0); return number; }
    let lines = "", isSimple = /^(GET|HEAD|POST)$/.test(method);
    for (const [name, value] of headers) {
        if (forbidden.test(name) || /[\r\n\0]/.test(value) || !/^[!#$%&'*+.^_`|~0-9a-z-]+$/.test(name)) continue;
        lines += name + ": " + value + "\r\n";
        if (!(/^(accept|accept-language|content-language)$/.test(name) || name === "content-type" && /^(application\/x-www-form-urlencoded|multipart\/form-data|text\/plain)\b/i.test(value))) isSimple = false;
    }
    if (!native.fetch(number, method, url.href.replace(/#.*$/, ""), lines, body, isOpen, isSimple, credentials === "include")) setTimeout(() => { if (pending.delete(number)) done(-1, address, "", null); }, 0);
    return number;
};
native.setAnswer((number, ...answer) => { const done = pending.get(number); if (pending.delete(number)) done(...answer); });
const stopAsking = number => { if (pending.delete(number)) native.stopFetching(number); };
const headersOf = (lines, isOpen) => new Headers(lines.split("\r\n").filter(Boolean).map(line => { const mark = line.indexOf(":"); return [line.slice(0, mark), line.slice(mark + 1)]; }));
const bodyMembers = {
    get body() { const own = this[hidden]; if (!own.bytes) return null; return own.stream ??= { locked: false, getReader: () => { let isRead = false; return { read: () => { if (isRead) return Promise.resolve({ done: true, value: undefined }); isRead = true; this[hidden].isUsed = true; return Promise.resolve({ done: false, value: own.bytes }); }, cancel: () => Promise.resolve(), releaseLock() {}, closed: Promise.resolve() }; }, cancel: () => Promise.resolve() }; }, get bodyUsed() { return this[hidden].isUsed; },
    text() { return takeBody(this).then(bytes => new TextDecoder().decode(bytes)); }, json() { return this.text().then(JSON.parse); }, arrayBuffer() { return takeBody(this).then(bytes => bytes.slice().buffer); }, bytes() { return takeBody(this); }, blob() { return takeBody(this).then(bytes => new Blob([bytes], { type: this.headers.get("content-type") ?? "" })); }, formData() { return this.text().then(text => { const made = new FormData(); for (const [name, value] of new URLSearchParams(text)) made.append(name, value); return made; }); }
};
const takeBody = from => { const own = from[hidden]; if (own.isUsed) return Promise.reject(new TypeError("It was read already")); own.isUsed = true; return Promise.resolve(own.bytes ?? new Uint8Array(0)); };
const asBytes = body => typeof body === "string" ? new TextEncoder().encode(body) : body;
class Request {
    constructor(from, init = {}) {
        const other = from instanceof Request ? from : null, [body, kind] = init.body !== undefined ? bodyOf(init.body) : [other?.[hidden].bytes ?? null, null];
        this.url = other ? other.url : new URL(from, document.baseURI).href; this.method = (init.method ?? other?.method ?? "GET").replace(/^(get|post|put|delete|head|options)$/i, text => text.toUpperCase()); this.headers = new Headers(init.headers ?? other?.headers); this.mode = init.mode ?? other?.mode ?? "cors"; this.credentials = init.credentials ?? other?.credentials ?? "same-origin"; this.signal = init.signal ?? other?.signal ?? new AbortSignal(); this.redirect = init.redirect ?? "follow"; this.cache = init.cache ?? "default"; this.referrer = "about:client"; this.integrity = "";
        if (body !== null && /^(GET|HEAD)$/.test(this.method)) throw new TypeError("A request of that kind has nothing in it");
        if (kind && !this.headers.has("content-type")) this.headers.set("content-type", kind);
        define(this, hidden, { value: { bytes: asBytes(body), isUsed: false } });
    }
    clone() { return new Request(this); }
}
class Response {
    constructor(body = null, init = {}) { const [bytes, kind] = bodyOf(body); this.status = init.status ?? 200; this.statusText = init.statusText ?? ""; this.headers = new Headers(init.headers); this.type = "default"; this.url = ""; this.redirected = false; if (kind && !this.headers.has("content-type")) this.headers.set("content-type", kind); define(this, hidden, { value: { bytes: asBytes(bytes), isUsed: false } }); }
    get ok() { return this.status >= 200 && this.status < 300; } clone() { const made = new Response(this[hidden].bytes, this); made.url = this.url; made.type = this.type; return made; }
    static json(value, init = {}) { const made = new Response(JSON.stringify(value), init); made.headers.set("content-type", "application/json"); return made; } static error() { const made = new Response(); made.status = 0; made.type = "error"; return made; } static redirect(address, status = 302) { return new Response(null, { status, headers: { location: address } }); }
}
copy(Request.prototype, bodyMembers); copy(Response.prototype, bodyMembers);
const fetch = (from, init) => new Promise((yes, no) => {
    const request = new Request(from, init), { signal } = request, isOpen = request.mode === "no-cors";
    if (signal.aborted) { no(signal.reason); return; }
    const number = ask(request.method, request.url, request.headers, request[hidden].bytes, { isOpen, credentials: request.credentials, mode: request.mode }, (status, address, lines, bytes) => {
        if (status < 0) { no(new TypeError("Failed to fetch " + request.url)); return; }
        const answer = new Response(null); answer[hidden].bytes = status === 204 || isOpen && status === 0 ? null : bytes;
        answer.status = status; answer.headers = headersOf(lines); answer.url = address; answer.redirected = address !== request.url.replace(/#.*$/, ""); answer.type = isOpen && status === 0 ? "opaque" : new URL(address).origin === location.origin ? "basic" : "cors";
        yes(answer);
    });
    signal.addEventListener("abort", () => { stopAsking(number); no(signal.reason); });
});
class XMLHttpRequestUpload extends EventTarget {}
class XMLHttpRequest extends EventTarget {
    readyState = 0; status = 0; statusText = ""; responseURL = ""; responseType = ""; timeout = 0; withCredentials = false; upload = new XMLHttpRequestUpload();
    open(method, address, isAsync = true) { this.abort(); define(this, hidden, { configurable: true, value: { method: String(method).toUpperCase(), address: new URL(address, document.baseURI).href, headers: new Headers(), answer: null, bytes: null, number: 0, isAsync } }); this.status = 0; this.change(1); }
    change(state) { this.readyState = state; simple(this, "readystatechange"); }
    setRequestHeader(name, value) { if (this.readyState !== 1) fail("InvalidStateError", "It is not open"); this[hidden].headers.append(name, value); } overrideMimeType() {}
    send(body = null) {
        const own = this[hidden];
        if (this.readyState !== 1) fail("InvalidStateError", "It is not open");
        let [content, kind] = bodyOf(/^(GET|HEAD)$/.test(own.method) ? null : body);
        if (kind && !own.headers.has("content-type")) own.headers.set("content-type", kind);
        if (!own.isAsync && own.method === "GET") { const answer = native.fetchNow(own.address); this.finish(answer === null ? -1 : 200, own.address, "", answer === null ? null : new TextEncoder().encode(answer)); return; }
        own.number = ask(own.method, own.address, own.headers, content, { credentials: this.withCredentials ? "include" : "same-origin" }, (...answer) => this.finish(...answer));
        simple(this, "loadstart");
        if (this.timeout) own.timer = setTimeout(() => { if (this.readyState === 4) return; stopAsking(own.number); this.end("timeout"); }, this.timeout);
    }
    finish(status, address, lines, bytes) {
        const own = this[hidden];
        clearTimeout(own.timer);
        if (status < 0) { this.end("error"); return; }
        this.status = status; this.statusText = status === 200 ? "OK" : ""; this.responseURL = address; own.answer = headersOf(lines); own.bytes = bytes ?? new Uint8Array(0);
        this.change(2); if (this.readyState !== 2) return; this.change(3); if (this.readyState !== 3) return; this.readyState = 4; simple(this, "readystatechange");
        const seen = { lengthComputable: true, loaded: own.bytes.length, total: own.bytes.length }; for (const type of ["progress", "load", "loadend"]) fire(this, new ProgressEvent(type, seen));
    }
    end(type) { this.status = 0; if (this[hidden]) this[hidden].bytes = null; this.readyState = 4; simple(this, "readystatechange"); fire(this, new ProgressEvent(type)); fire(this, new ProgressEvent("loadend")); }
    abort() { const own = this[hidden]; if (own?.number && this.readyState > 0 && this.readyState < 4) { stopAsking(own.number); this.end("abort"); this.readyState = 0; } }
    getResponseHeader(name) { return this[hidden]?.answer?.get(name) ?? null; } getAllResponseHeaders() { return this[hidden]?.answer ? [...this[hidden].answer].map(([name, value]) => name + ": " + value + "\r\n").join("") : ""; }
    get responseText() { const own = this[hidden]; return this.readyState < 3 || !own?.bytes ? "" : own.text ??= new TextDecoder().decode(own.bytes); } get responseXML() { return this.responseText ? new DOMParser().parseFromString(this.responseText, "text/xml") : null; }
    get response() { const own = this[hidden], kind = this.responseType; if (!kind || kind === "text") return this.responseText; if (this.readyState < 4 || !own?.bytes) return null; if (kind === "json") try { return own.json ??= JSON.parse(this.responseText); } catch { return null; } if (kind === "arraybuffer") return own.buffer ??= own.bytes.slice().buffer; if (kind === "blob") return own.blob ??= new Blob([own.bytes], { type: this.getResponseHeader("content-type") ?? "" }); return this.responseXML; }
}
give(XMLHttpRequest, { UNSENT: 0, OPENED: 1, HEADERS_RECEIVED: 2, LOADING: 3, DONE: 4 }); give(XMLHttpRequest.prototype, { UNSENT: 0, OPENED: 1, HEADERS_RECEIVED: 2, LOADING: 3, DONE: 4 });
for (const kind of [XMLHttpRequest, XMLHttpRequestUpload]) addHandlers(kind.prototype, ["readystatechange", "load", "loadend", "loadstart", "error", "abort", "timeout", "progress"]);
expose({ Headers, Request, Response, fetch, XMLHttpRequest, XMLHttpRequestUpload, Blob, File, FileReader, FormData });

class TextEncoder { get encoding() { return "utf-8"; } encode(text = "") { return native.encode(String(text)); } encodeInto(text, into) { const bytes = this.encode(text).subarray(0, into.length); into.set(bytes); return { read: text.length, written: bytes.length }; } }
class TextDecoder { constructor(kind = "utf-8", options = {}) { this.encoding = small(kind); this.fatal = !!options.fatal; this.ignoreBOM = !!options.ignoreBOM; } decode(bytes) { if (bytes === undefined) return ""; const list = bytes instanceof ArrayBuffer ? new Uint8Array(bytes) : new Uint8Array(bytes.buffer, bytes.byteOffset, bytes.byteLength); if (/^(utf-?16|ucs-2)/.test(this.encoding)) { let text = ""; for (let index = 0; index + 1 < list.length; index += 2) text += String.fromCharCode(list[index] | list[index + 1] << 8); return text; } if (/^(iso-8859|windows-125|latin|ascii|us-ascii)/.test(this.encoding)) return Array.from(list, one => String.fromCharCode(one)).join(""); return native.decode(list); } }
const crypto = { getRandomValues(list) { native.random(new Uint8Array(list.buffer, list.byteOffset, list.byteLength)); return list; }, randomUUID() { const bytes = this.getRandomValues(new Uint8Array(16)); bytes[6] = bytes[6] & 15 | 64; bytes[8] = bytes[8] & 63 | 128; const text = Array.from(bytes, one => one.toString(16).padStart(2, "0")).join(""); return text.replace(/^(.{8})(.{4})(.{4})(.{4})(.{12})$/, "$1-$2-$3-$4-$5"); } };
expose({ TextEncoder, TextDecoder, crypto, Crypto: class Crypto {} });

// MARK: What a site keeps on this computer

const storeOf = (load, save) => {
    let map = null;
    const own = () => map ??= load(), store = Object.create(Storage.prototype, Object.fromEntries(Object.entries({
        getItem: name => own().get(String(name)) ?? null, setItem(name, value) { name = String(name); value = String(value); if (value.length > 5e6) fail("QuotaExceededError", "That is too much"); if (own().get(name) === value) return; own().set(name, value); save(map); }, removeItem(name) { if (own().delete(String(name))) save(map); }, clear() { if (own().size) { own().clear(); save(map); } }, key: index => [...own().keys()][index] ?? null
    }).map(([name, value]) => [name, { value, configurable: true }])));
    return new Proxy(store, { get(target, name) { return name === "length" ? own().size : typeof name === "symbol" || name in target ? target[name] : own().get(name); }, set(target, name, value) { target.setItem(name, value); return true; }, has(target, name) { return name in target || own().has(name); }, deleteProperty(target, name) { target.removeItem(name); return true; }, ownKeys: () => [...own().keys()], getOwnPropertyDescriptor(target, name) { return own().has(name) ? { value: own().get(name), writable: true, enumerable: true, configurable: true } : undefined; } });
};
class Storage {}
const localStorage = storeOf(() => { try { return new Map(JSON.parse(native.readStore() || "[]")); } catch { return new Map(); } }, map => native.writeStore(JSON.stringify([...map]))), sessionStorage = storeOf(() => new Map(), () => {});
expose({ Storage, localStorage, sessionStorage });

// MARK: What there is so that pages find it

const hollow = names => { for (const name of names.split(" ")) if (!(name in window)) expose({ [name]: { [name]: class { constructor() { throw new TypeError("Illegal constructor"); } } }[name] }); };
hollow("DocumentType NamedNodeMap DOMStringMap DOMRectList DOMImplementation MutationRecord ResizeObserverEntry ResizeObserverSize StyleSheetList CSSRule CSSRuleList CSSStyleRule CSSMediaRule CSSKeyframesRule CustomElementRegistry ValidityState FileList DataTransfer MimeTypeArray PluginArray Plugin Screen Performance PerformanceEntry PerformanceNavigationTiming VisualViewport HTMLOptionsCollection HTMLFormControlsCollection RadioNodeList HTMLAllCollection HTMLFontElement HTMLModElement HTMLParamElement HTMLFrameElement HTMLFrameSetElement HTMLTableCaptionElement HTMLTableColElement HTMLMarqueeElement HTMLDirectoryElement XMLHttpRequestEventTarget XMLDocument CDATASection ProcessingInstruction StaticRange AbstractRange Animation KeyframeEffect TimeRanges MessagePort TextTrack TextTrackList CanvasRenderingContext2D ImageData Path2D ElementInternals BeforeUnloadEvent CompositionEvent CloseEvent DOMStringList MathMLElement SVGAElement SVGPathElement SVGGElement SVGUseElement SVGSymbolElement SVGTextElement SVGRectElement SVGCircleElement SVGLineElement SVGPolygonElement SVGPolylineElement SVGEllipseElement SVGImageElement SVGDefsElement SVGTitleElement SVGStyleElement SVGScriptElement SVGGeometryElement SVGTextContentElement SVGForeignObjectElement SVGLinearGradientElement SVGClipPathElement SVGMaskElement");
class DOMPoint { constructor(x = 0, y = 0, z = 0, w = 1) { Object.assign(this, { x, y, z, w }); } static fromPoint(from = {}) { return new DOMPoint(from.x, from.y, from.z, from.w); } }
class DOMMatrix { constructor(from) { const parts = Array.isArray(from) ? from : /matrix\(([^)]*)\)/.exec(from ?? "")?.[1].split(",").map(Number) ?? [1, 0, 0, 1, 0, 0]; [this.a, this.b, this.c, this.d, this.e, this.f] = parts; this.m11 = this.a; this.m12 = this.b; this.m21 = this.c; this.m22 = this.d; this.m41 = this.e; this.m42 = this.f; } get isIdentity() { return this.a === 1 && this.d === 1 && !this.b && !this.c && !this.e && !this.f; } }
// Connections that stay open. There are none yet, so they fail as they do where the server does not answer.
class WebSocket extends EventTarget { constructor(address) { super(); this.url = String(address); this.readyState = 0; this.bufferedAmount = 0; this.protocol = this.extensions = ""; this.binaryType = "blob"; setTimeout(() => { if (this.readyState === 3) return; this.readyState = 3; simple(this, "error"); fire(this, Object.assign(new Event("close"), { code: 1006, reason: "", wasClean: false })); }, 0); } send() { fail("InvalidStateError", "It is not open"); } close() { this.readyState = 3; } }
class EventSource extends EventTarget { constructor(address) { super(); this.url = String(address); this.readyState = 0; setTimeout(() => { this.readyState = 2; simple(this, "error"); }, 0); } close() { this.readyState = 2; } }
for (const kind of [WebSocket, EventSource]) { addHandlers(kind.prototype, ["open", "message", "error", "close"]); const states = { CONNECTING: 0, OPEN: 1, CLOSING: 2, CLOSED: kind === WebSocket ? 3 : 2 }; give(kind, states); give(kind.prototype, states); }
class ReadableStream {
    constructor(source = {}) {
        const own = { list: [], waiting: [], isClosed: false, problem: null, locked: false, source };
        define(this, hidden, { value: own });
        own.controller = { get desiredSize() { return 1 - own.list.length; }, enqueue: value => { const next = own.waiting.shift(); if (next) next.yes({ value, done: false }); else own.list.push(value); }, close: () => { own.isClosed = true; for (const next of own.waiting.splice(0)) next.yes({ value: undefined, done: true }); }, error: problem => { own.problem = { problem }; for (const next of own.waiting.splice(0)) next.no(problem); } };
        Promise.resolve(source.start?.(own.controller)).catch(own.controller.error);
    }
    get locked() { return this[hidden].locked; }
    getReader() {
        const own = this[hidden]; own.locked = true;
        const read = () => own.list.length ? Promise.resolve({ value: own.list.shift(), done: false }) : own.problem ? Promise.reject(own.problem.problem) : own.isClosed ? Promise.resolve({ value: undefined, done: true }) : new Promise((yes, no) => { own.waiting.push({ yes, no }); if (own.source.pull) Promise.resolve(own.source.pull(own.controller)).catch(own.controller.error); });
        return { read, releaseLock() { own.locked = false; }, cancel: reason => this.cancel(reason), closed: new Promise(() => {}) };
    }
    cancel(reason) { this[hidden].isClosed = true; this[hidden].list = []; return Promise.resolve(this[hidden].source.cancel?.(reason)); }
    async *[Symbol.asyncIterator]() { const reader = this.getReader(); for (;;) { const { value, done } = await reader.read(); if (done) return; yield value; } }
    tee() { const lists = [[], []], reader = this.getReader(); let end = null; const part = own => new ReadableStream({ async pull(controller) { if (!lists[own].length) { end ??= reader.read(); const { value, done } = await end; end = null; if (done) { controller.close(); return; } lists[own].push(value); lists[1 - own].push(value); } controller.enqueue(lists[own].shift()); } }); return [part(0), part(1)]; }
}
expose({ DOMPoint, DOMPointReadOnly: DOMPoint, DOMMatrix, DOMMatrixReadOnly: DOMMatrix, WebKitCSSMatrix: DOMMatrix, WebSocket, EventSource, ReadableStream, reportError: report, captureEvents() {}, releaseEvents() {}, crossOriginIsolated: false, locationbar: { visible: true }, menubar: { visible: true }, toolbar: { visible: true }, statusbar: { visible: true }, personalbar: { visible: true }, moveBy() {}, resizeBy() {}, NamedNodeMap: Array });

// MARK: The window

const written = value => { if (typeof value === "string") return value; if (value instanceof Error) return value + traceOf(value); if (native.isNode(value)) return value.nodeType === 1 ? "<" + value.localName + (value.id ? " id=" + value.id : "") + ">" : value.nodeName; if (typeof value === "object" && value !== null) try { return JSON.stringify(value) ?? String(value); } catch { return Object.prototype.toString.call(value); } return String(value); };
const counts = {}, starts = {}, note = kind => (...values) => native.note(kind + values.map(written).join(" "));
const console = { log: note(""), info: note(""), debug: note(""), dir: note(""), table: note(""), warn: note("warning: "), error: note("error: "), trace: note("trace: "), group: note(""), groupCollapsed: note(""), groupEnd() {}, clear() {}, assert(holds, ...values) { if (!holds) console.error("not so:", ...values); }, count(name = "default") { console.log(name + ": " + (counts[name] = (counts[name] ?? 0) + 1)); }, countReset(name = "default") { counts[name] = 0; }, time(name = "default") { starts[name] = performance.now(); }, timeEnd(name = "default") { console.log(name + ": " + (performance.now() - starts[name]) + " ms"); }, timeLog(name = "default") { this.timeEnd(name); }, timeStamp() {}, profile() {}, profileEnd() {} };
const navigator = { userAgent: "Mozilla/5.0 (X51) X51/1.0", appName: "Netscape", appVersion: "5.0 (X51)", appCodeName: "Mozilla", product: "Gecko", productSub: "20030107", vendor: "", platform: "X51", language: "en-US", languages: Object.freeze(["en-US", "en"]), onLine: true, cookieEnabled: true, doNotTrack: null, maxTouchPoints: 0, hardwareConcurrency: 1, webdriver: false, plugins: listLike([]), mimeTypes: listLike([]), javaEnabled: () => false, sendBeacon(address, body) { try { ask("POST", new URL(address, document.baseURI).href, new Headers(bodyOf(body)[1] ? [["content-type", bodyOf(body)[1]]] : []), bodyOf(body)[0], { isOpen: true, credentials: "include" }, () => {}); return true; } catch { return false; } }, clipboard: { writeText: () => Promise.reject(new DOMException("Pages may not copy", "NotAllowedError")), readText: () => Promise.reject(new DOMException("Pages may not paste", "NotAllowedError")) }, pdfViewerEnabled: false, vendorSub: "", userActivation: { isActive: true, hasBeenActive: true }, locks: { request: async (name, options, call) => (call ?? options)({ name }) }, permissions: { query: () => Promise.resolve({ state: "denied", addEventListener() {}, removeEventListener() {} }) } };
const queryLists = new Set();
class MediaQueryList extends EventTarget { constructor(media) { super(); this.media = String(media); define(this, hidden, { writable: true, value: native.media(this.media) }); queryLists.add(this); } get matches() { return native.media(this.media); } addListener(call) { this.addEventListener("change", call); } removeListener(call) { this.removeEventListener("change", call); } }
addHandlers(MediaQueryList.prototype, ["change"]);
const computedKey = keyFor("computed");
const getComputedStyle = (target, part) => {
    if (!(target instanceof Element)) throw new TypeError("It needs an element");
    if (part && part !== "null" && /^:/.test(part)) return new Proxy({}, { get: (own, name) => name === "getPropertyValue" ? () => "" : name === "content" ? "none" : "" });
    return once(target, computedKey, () => {
        const value = name => { name = cssName(String(name)); if (name === "width" || name === "height") { const own = native.box(target); return own[7] ? Math.round((own[name === "width" ? 8 : 9] ?? 0) * 1000) / 1000 + "px" : "auto"; } if (/^(margin|padding|border-width|border-radius)$/.test(name)) { if (name === "border-radius") return "0px"; const sides = ["top", "right", "bottom", "left"].map(side => native.style(target, name === "border-width" ? "border-" + side + "-width" : name + "-" + side)); return sides.every(one => one === sides[0]) ? sides[0] : sides.join(" "); } return native.style(target, name) ?? ""; };
        return new Proxy({}, { get(own, name) { if (typeof name === "symbol") return undefined; if (name === "getPropertyValue") return value; if (name === "getPropertyPriority") return () => ""; if (name === "length") return 0; if (name === "cssText") return ""; return value(name); }, has: (own, name) => typeof name === "string" && native.knowsProperty(cssName(name)), set() { fail("NoModificationAllowedError", "This is only to be read"); } });
    });
};
const CSS = { escape: text => String(text).replace(/^-$|^-?\d|[^\w\-\u0080-\uffff]/g, letters => letters === "-" ? "\\-" : letters.replace(/\d/, digit => "\\3" + digit + " ").replace(/[^\w\-\u0080-\uffff\\ ]/g, "\\$&")), supports(name, value) { if (value === undefined) { const found = /^\s*\(?\s*([\w-]+)\s*:/.exec(name); return found ? native.knowsProperty(small(found[1])) : false; } return native.knowsProperty(small(name)); } };
const scrollWindow = (x, y) => { const place = typeof x === "object" && x ? x.top : y; if (place !== undefined) native.scrollTo(+place || 0); };
expose({
    console, navigator, Navigator: class Navigator {}, clientInformation: navigator, MediaQueryList, matchMedia: media => new MediaQueryList(media), getComputedStyle, CSS, getSelection: () => selection,
    scrollTo: scrollWindow, scroll: scrollWindow, scrollBy(x, y) { scrollWindow(0, window.scrollY + ((typeof x === "object" && x ? x.top : y) || 0)); },
    alert(text = "") { native.say(String(text)); }, confirm: text => native.ask(String(text ?? "")), prompt: () => null, print() {}, open(address) { if (address) location.href = address; return null; }, close() {}, focus() {}, blur() {}, stop() {}, moveTo() {}, resizeTo() {},
    postMessage(data) { const copied = structuredClone(data); setTimeout(() => fire(window, new MessageEvent("message", { data: copied, origin: location.origin, source: window })), 0); },
    name: "", status: "", closed: false, length: 0, opener: null, frameElement: null, isSecureContext: native.address().startsWith("https:"), origin: location.origin, devicePixelRatio: native.view()[3], screenX: 0, screenY: 0, screenLeft: 0, screenTop: 0, external: {}, chrome: undefined, scrollbars: { visible: true }, visualViewport: Object.assign(new EventTarget(), { scale: 1, offsetLeft: 0, offsetTop: 0, get width() { return window.innerWidth; }, get height() { return window.innerHeight; }, get pageTop() { return window.scrollY; } })
});
delete window.chrome;
expose({ MessageChannel: class MessageChannel { constructor() { const make = () => Object.assign(new EventTarget(), { start() {}, close() {} }), [one, other] = [make(), make()], link = (from, to) => { from.postMessage = data => { const copied = structuredClone(data); setTimeout(() => { const event = new MessageEvent("message", { data: copied }); fire(to, event); }, 0); }; addHandlers(from, ["message"]); }; link(one, other); link(other, one); this.port1 = one; this.port2 = other; } }, BroadcastChannel: class BroadcastChannel extends EventTarget { constructor(name) { super(); this.name = name; } postMessage() {} close() {} } });
for (const name of ["window", "self", "frames", "parent", "top"]) define(window, name, { value: window, configurable: true, writable: name !== "window", enumerable: true });
define(window, "document", { value: document, enumerable: true, configurable: true });
for (const [name, get] of Object.entries({ innerWidth: () => native.view()[0], innerHeight: () => native.view()[1], outerWidth: () => native.view()[0], outerHeight: () => native.view()[1], scrollY: () => native.view()[2], pageYOffset: () => native.view()[2], scrollX: () => 0, pageXOffset: () => 0, screen: () => ({ width: Math.max(1024, native.view()[0]), height: Math.max(768, native.view()[1]), availWidth: Math.max(1024, native.view()[0]), availHeight: Math.max(768, native.view()[1]), colorDepth: 24, pixelDepth: 24, orientation: { type: "landscape-primary", angle: 0, addEventListener() {} } }), event: () => current }))
    define(window, name, { get, set(value) { define(window, name, { value, writable: true, configurable: true }); }, configurable: true, enumerable: true });
Object.setPrototypeOf(window, Object.create(EventTarget.prototype, { constructor: { value: class Window {} } }));
expose({ Window: Object.getPrototypeOf(window).constructor });
for (const name of ["addEventListener", "removeEventListener", "dispatchEvent"]) expose({ [name]: EventTarget.prototype[name].bind(window) });
addHandlers(window, [...handlerNames, "hashchange", "popstate", "message", "messageerror", "beforeunload", "unload", "pagehide", "pageshow", "storage", "online", "offline", "languagechange", "unhandledrejection", "rejectionhandled"]);
if (typeof Intl === "undefined") {
    const grouped = (number, options = {}) => { const least = options.minimumFractionDigits ?? (options.style === "currency" ? 2 : 0), most = options.maximumFractionDigits ?? Math.max(least, options.style === "currency" ? 2 : options.style === "percent" ? 0 : 3); let [whole, part = ""] = Math.abs(options.style === "percent" ? number * 100 : number).toFixed(most).split("."); while (part.length > least && part.endsWith("0")) part = part.slice(0, -1); if (options.useGrouping !== false) whole = whole.replace(/\B(?=(\d{3})+$)/g, ","); return (number < 0 ? "-" : "") + ({ USD: "$", EUR: "€", GBP: "£", JPY: "¥" }[options.currency] ?? (options.currency ? options.currency + " " : "")) + whole + (part ? "." + part : "") + (options.style === "percent" ? "%" : ""); };
    const months = "January February March April May June July August September October November December".split(" "), days = "Sunday Monday Tuesday Wednesday Thursday Friday Saturday".split(" "), two = number => String(number).padStart(2, "0");
    const dated = (date, options = {}) => {
        const isUniversal = /^(UTC|GMT)$/.test(options.timeZone ?? ""), get = part => isUniversal ? date["getUTC" + part]() : date["get" + part]();
        let { weekday, year, month, day, hour, minute, second, dateStyle, timeStyle } = options;
        if (dateStyle) { weekday = dateStyle === "full" ? "long" : undefined; month = { full: "long", long: "long", medium: "short", short: "numeric" }[dateStyle]; day = year = "numeric"; } if (timeStyle) { hour = minute = "2-digit"; second = timeStyle === "short" ? undefined : "2-digit"; }
        if (!weekday && !year && !month && !day && !hour && !minute && !second) year = month = day = "numeric";
        const isWord = month === "long" || month === "short", name = month === "long" ? months[get("Month")] : months[get("Month")].slice(0, 3), dayText = day === "2-digit" ? two(get("Date")) : get("Date"), yearText = year === "2-digit" ? two(get("FullYear") % 100) : get("FullYear");
        const dateText = isWord ? [weekday && (weekday === "long" ? days[get("Day")] : days[get("Day")].slice(0, 3)), [name, day && dayText].filter(Boolean).join(" "), year && yearText].filter(Boolean).join(", ").replace(/^(\w+), (\d+)$/, "$1 $2") : [weekday && (weekday === "long" ? days[get("Day")] : days[get("Day")].slice(0, 3)), [month && (month === "2-digit" ? two(get("Month") + 1) : get("Month") + 1), day && dayText, year && yearText].filter(Boolean).join("/")].filter(Boolean).join(", ");
        const isHalf = !(options.hour12 === false || options.hourCycle === "h23"), hours = get("Hours"), timeText = hour || minute || second ? [hour && (isHalf ? hours % 12 || 12 : two(hours)), (minute || hour && second) && two(get("Minutes")), second && two(get("Seconds"))].filter(one => one !== undefined && one !== false).join(":") + (hour && isHalf ? hours < 12 ? " AM" : " PM" : "") : "";
        return [dateText, timeText].filter(Boolean).join(", ");
    };
    const kinds = {
        NumberFormat: options => ({ format: number => grouped(Number(number), options), formatToParts: number => [{ type: "integer", value: grouped(Number(number), options) }] }), DateTimeFormat: options => ({ format: date => dated(new Date(date ?? Date.now()), options), formatToParts: date => [{ type: "literal", value: dated(new Date(date ?? Date.now()), options) }] }),
        PluralRules: options => ({ select: number => options.type === "ordinal" ? number % 10 === 1 && number % 100 !== 11 ? "one" : number % 10 === 2 && number % 100 !== 12 ? "two" : number % 10 === 3 && number % 100 !== 13 ? "few" : "other" : number === 1 ? "one" : "other" }), Collator: options => ({ compare: (one, other) => options.numeric && !isNaN(one) && !isNaN(other) ? one - other : one < other ? -1 : one > other ? 1 : 0 }),
        RelativeTimeFormat: options => ({ format(number, unit) { unit = unit.replace(/s$/, ""); const size = Math.abs(number), words = size + " " + unit + (size === 1 ? "" : "s"); return options.numeric === "auto" && unit === "day" && size < 2 ? ["yesterday", "today", "tomorrow"][number + 1] : number < 0 || Object.is(number, -0) ? words + " ago" : "in " + words; } }), ListFormat: options => ({ format(list) { const all = [...list], last = all.pop(), word = options.type === "disjunction" ? "or" : "and"; return all.length ? all.join(", ") + (all.length > 1 ? ", " : " ") + word + " " + last : last ?? ""; } })
    };
    const Intl = {};
    for (const name in kinds) Intl[name] = Object.assign(function (locale, options = {}) { const made = kinds[name](options ?? {}); made.resolvedOptions = () => ({ locale: "en-US", timeZone: "UTC", calendar: "gregory", numberingSystem: "latn", ...options }); return made; }, { supportedLocalesOf: list => [list].flat() });
    expose({ Intl });
    give(Number.prototype, { toLocaleString(locale, options) { return isFinite(this) ? grouped(+this, options) : String(+this); } });
    give(Date.prototype, { toLocaleDateString(locale, options) { return dated(this, options); }, toLocaleTimeString(locale, options) { return dated(this, options ?? { hour: "numeric", minute: "2-digit", second: "2-digit" }); }, toLocaleString(locale, options) { return dated(this, options ?? { year: "numeric", month: "numeric", day: "numeric", hour: "numeric", minute: "2-digit", second: "2-digit" }); } });
}
give(performance, { addEventListener() {}, removeEventListener() {}, clearResourceTimings() {}, setResourceTimingBufferSize() {}, toJSON: () => ({}), mark: name => ({ name, startTime: performance.now() }), measure: name => ({ name, duration: 0 }), clearMarks() {}, clearMeasures() {}, getEntries: () => [], getEntriesByType: () => [], getEntriesByName: () => [], timing: { navigationStart: Date.now(), domContentLoadedEventEnd: 0, loadEventEnd: 0 }, navigation: { type: 0, redirectCount: 0 } });

// MARK: What Script.c tells

for (const [name, thing] of Object.entries({ Navigator: navigator, Location: location, History: history, Crypto: crypto, console, Performance: performance, CSS })) tag(thing, name);
let current;
const keyNumbers = { Enter: 13, Escape: 27, Backspace: 8, Tab: 9, " ": 32, ArrowLeft: 37, ArrowUp: 38, ArrowRight: 39, ArrowDown: 40, PageUp: 33, PageDown: 34, End: 35, Home: 36, Delete: 46 };
const kindsOfEvents = { click: MouseEvent, dblclick: MouseEvent, mousedown: MouseEvent, mouseup: MouseEvent, mousemove: MouseEvent, mouseover: MouseEvent, mouseout: MouseEvent, mouseenter: MouseEvent, mouseleave: MouseEvent, pointerdown: PointerEvent, pointerup: PointerEvent, pointermove: PointerEvent, pointerover: PointerEvent, pointerout: PointerEvent, pointerenter: PointerEvent, pointerleave: PointerEvent, wheel: WheelEvent, keydown: KeyboardEvent, keyup: KeyboardEvent, keypress: KeyboardEvent, focus: FocusEvent, blur: FocusEvent, focusin: FocusEvent, focusout: FocusEvent, input: InputEvent, beforeinput: InputEvent, submit: SubmitEvent };
const quiet = new Set(["focus", "blur", "mouseenter", "mouseleave", "pointerenter", "pointerleave", "load", "error", "toggle", "scroll", "invalid"]), final = new Set(["input", "change", "focus", "blur", "focusin", "focusout", "load", "error", "toggle", "scroll", "mouseenter", "mouseleave", "pointerenter", "pointerleave"]);
native.setTeller((target, type, x, y, button, clicks, modifiers, key, code, text, down, other) => {
    const kind = kindsOfEvents[type] ?? Event, number = keyNumbers[key] ?? (key?.length === 1 ? key.toUpperCase().charCodeAt(0) : 0);
    const event = new kind(type, { bubbles: !quiet.has(type), cancelable: !final.has(type), composed: true, view: window, detail: clicks, clientX: x, clientY: y, screenX: x, screenY: y, button, buttons: /down|move/.test(type) && clicks ? 1 : 0, shiftKey: !!(modifiers & 1), ctrlKey: !!(modifiers & 2), altKey: !!(modifiers & 4), metaKey: !!(modifiers & 8), key, code, keyCode: type === "keypress" ? key?.charCodeAt(0) ?? 0 : number, which: type === "keypress" ? key?.charCodeAt(0) ?? 0 : kind === KeyboardEvent ? number : 1, charCode: type === "keypress" ? key?.charCodeAt(0) ?? 0 : 0, data: text ?? null, inputType: text ? "insertText" : "deleteContentBackward", deltaY: down, submitter: other, relatedTarget: other });
    const before = current; current = event;
    try { return fire(target ?? document, event); } finally { current = before; }
});
native.setWindowTeller((type, value, oldAddress) => {
    if (type === "interactive" || type === "complete") { state = type; simple(document, "readystatechange"); return true; }
    if (type === "DOMContentLoaded") return simple(document, type, true);
    if (type === "look") { for (const one of [...lookers]) one.look(); return true; }
    if (type === "resize") { for (const one of queryLists) { const matches = one.matches; if (one[hidden] !== matches) { one[hidden] = matches; fire(one, new MediaQueryListEvent("change", { matches, media: one.media })); } } simple(window.visualViewport, "resize"); }
    if (type === "scroll") { simple(document, "scroll", true); return true; }
    if (type === "popstate") { historyState = states.get(location.href) ?? null; return fire(window, new PopStateEvent("popstate", { state: historyState })); }
    if (type === "hashchange") return fire(window, new HashChangeEvent("hashchange", { oldURL: oldAddress, newURL: location.href }));
    if (type === "beforeunload") { const event = new Event("beforeunload", { cancelable: true }); return fire(window, event); }
    return simple(window, type);
});
native.setReporter((problem, promise) => {
    if (promise) { const event = new PromiseRejectionEvent("unhandledrejection", { promise, reason: problem, cancelable: true }); if (fire(window, event)) native.note("error: in a promise: " + written(problem)); return; }
    report(problem);
});
})
