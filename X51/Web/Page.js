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
let elsewhere = null;               // what a worker's problems are told, while something of it runs
const report = problem => {
    if (elsewhere) { elsewhere(problem); return; }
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
        if (name.startsWith("offset")) { const box = this.target?.getBoundingClientRect?.(); return (this[axis] - (box ? name === "offsetX" ? box.left : box.top : 0)) / (box && this.target instanceof Element ? native.box(this.target)[14] : 1); }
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
    getBoundingClientRect() { const [x, y, width, height] = native.box(this).slice(10, 14); return box(x, y - window.scrollY, width, height); }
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
        const own = native.box(this), y = own[1], height = own[3] * own[14], view = window.innerHeight, block = how === false ? "end" : typeof how === "object" && how ? how.block ?? "start" : "start";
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
    setPointerCapture() { holder = this; } releasePointerCapture() { if (holder === this) holder = null; } hasPointerCapture() { return holder === this; }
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
    get offsetTop() { const around = this.offsetParent, own = native.box(this); return Math.round((own[1] - (around && around !== document.body ? native.box(around)[1] : 0)) / own[14]); }
    get offsetLeft() { const around = this.offsetParent, own = native.box(this); return Math.round((own[0] - (around && around !== document.body ? native.box(around)[0] : 0)) / own[14]); }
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
element("HTMLIFrameElement", "iframe", "srcdoc name allow width height loading referrerPolicy", "allowFullscreen", "", "src", { get contentWindow() { const identity = native.frameWindow(this); return identity === null ? null : windowFor(identity); }, get contentDocument() { return null; } });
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
const pictureAddress = Object.getOwnPropertyDescriptor(protos.img, "src");
define(protos.img, "src", { ...pictureAddress, set(value) { const blob = /^blob:/.test(value) ? blobs.get(String(value)) : null; pictureAddress.set.call(this, blob instanceof Blob ? "data:" + (blob.type || "image/png") + ";base64," + encodeBytes(blob[hidden]) : value); } });
const media = { play() { return Promise.reject(new DOMException("There is no sound or film here", "NotSupportedError")); }, pause() {}, load() {}, canPlayType(kind) { return /^audio\/(ogg.*opus|wav)/i.test(kind) ? "probably" : ""; }, get paused() { return true; }, get duration() { return NaN; }, currentTime: 0, volume: 1, playbackRate: 1, get textTracks() { return listLike([...this.querySelectorAll("track")].map(one => one.track)); }, addTextTrack() { return { addCue() {}, removeCue() {}, cues: listLike([]), mode: "hidden" }; }, get currentSrc() { return this.src; }, get seeking() { return false; }, get videoWidth() { return 0; }, get videoHeight() { return 0; }, get readyState() { return 0; }, get networkState() { return 3; }, get ended() { return false; }, get error() { return null; }, get buffered() { return { length: 0 }; } };
const films = new WeakMap();
// Attachment only: no codec is advertised until SourceBuffer input is available.
class SourceBufferList extends EventTarget {
    get length() { return 0; }
    *[Symbol.iterator]() {}
}
class MediaSource extends EventTarget {
    constructor() { super(); define(this, hidden, { value: { state: "closed", node: null, buffers: new SourceBufferList(), active: new SourceBufferList() } }); }
    get readyState() { return this[hidden].state; }
    get duration() { return NaN; }
    get sourceBuffers() { return this[hidden].buffers; }
    get activeSourceBuffers() { return this[hidden].active; }
    static isTypeSupported(type) { return false; }
    addSourceBuffer(type) {
        if (!arguments.length || !String(type)) throw new TypeError("A media type is required");
        if (this.readyState !== "open") fail("InvalidStateError", "The media source is not open");
        fail("NotSupportedError", "SourceBuffer input is not available");
    }
}
addHandlers(MediaSource.prototype, ["sourceopen", "sourceended", "sourceclose"]);
addHandlers(SourceBufferList.prototype, ["addsourcebuffer", "removesourcebuffer"]);
expose({ MediaSource, SourceBufferList });
const detachFilmSource = film => {
    const source = film.mediaSource;
    if (!source) return;
    film.mediaSource = null;
    source[hidden].node = null; source[hidden].state = "closed";
    setTimeout(() => simple(source, "sourceclose"), 0);
};
const filmOf = node => {
    if (!films.has(node)) films.set(node, { generation: 0, source: "", position: 0, duration: NaN, width: 0, height: 0, ready: 0, paused: true, ended: false, error: null, network: 0, pending: [], opened: false, timer: 0, loading: false, playing: false, volume: 1, muted: node.hasAttribute("muted") });
    return films.get(node);
};
const filmEvent = (node, film, kind) => { const generation = film.generation; setTimeout(() => { if (film.generation === generation) simple(node, kind); }, 0); };
const filmTimeUpdate = (node, film, force = false) => {
    if (film.timeEvent || !force && performance.now() - (film.lastTimeEvent ?? -Infinity) < 200) return;
    const generation = film.generation;
    film.timeEvent = setTimeout(() => {
        if (film.generation !== generation) return;
        simple(node, "timeupdate");
        if (film.generation !== generation) return;
        film.lastTimeEvent = performance.now(); film.timeEvent = 0;
    }, 0);
};
const rejectFilm = (film, name) => { for (const one of film.pending.splice(0)) one.no(new DOMException("Playback could not continue", name)); };
const stopFilm = (node, film) => {
    film.generation++; film.seeking = false; clearTimeout(film.timer); film.timer = 0;
    clearTimeout(film.timeEvent); film.timeEvent = 0; film.lastTimeEvent = -Infinity;
    film.resumeInput?.(); film.resumeInput = null;
    const reader = film.reader; film.reader = null; film.reading = false;
    film.abort?.abort(); film.abort = null;
    if (reader) reader.releaseLock();
    detachFilmSource(film);
    if (film.opened) native.video(node, 5);
    film.opened = film.loading = film.playing = false; film.input = null; film.inputOffset = 0;
    rejectFilm(film, "AbortError");
};
const failFilm = (node, film, code) => {
    clearTimeout(film.timer); film.timer = 0;
    film.resumeInput?.(); film.resumeInput = null;
    const reader = film.reader; film.reader = null; film.reading = false;
    film.abort?.abort(); film.abort = null;
    if (reader) reader.releaseLock();
    detachFilmSource(film);
    if (film.opened) native.video(node, 5);
    film.opened = film.loading = film.playing = false; film.paused = true; film.input = null; film.inputOffset = 0;
    film.error = { code, message: "The video could not be played" }; film.network = 3; film.seeking = false;
    rejectFilm(film, "NotSupportedError"); filmEvent(node, film, "error");
};
const updateFilm = (node, film, state) => {
    if (!state || state[7]) { failFilm(node, film, state?.[7] || 3); return false; }
    const [position, duration, width, height, ready, paused, ended] = state;
    if (!Object.is(duration, film.duration)) { film.duration = duration; filmEvent(node, film, "durationchange"); }
    if (width !== film.width || height !== film.height) { film.width = width; film.height = height; filmEvent(node, film, "resize"); }
    if (film.ready < 1 && ready >= 1) filmEvent(node, film, "loadedmetadata");
    if (film.ready < 2 && ready >= 2) filmEvent(node, film, "loadeddata");
    if (film.ready < 3 && ready >= 3) filmEvent(node, film, "canplay");
    film.ready = ready;
    if (position !== film.position) { film.position = position; filmTimeUpdate(node, film); }
    if (film.seeking && ready >= 2) { film.seeking = false; filmTimeUpdate(node, film, true); filmEvent(node, film, "seeked"); }
    if (!film.paused && !paused && ready >= 2 && !ended) {
        if (!film.playing) { film.playing = true; filmEvent(node, film, "playing"); }
        for (const one of film.pending.splice(0)) one.yes();
    }
    if (ended && !film.ended) { film.ended = true; film.paused = true; film.playing = false; rejectFilm(film, "AbortError"); filmTimeUpdate(node, film, true); filmEvent(node, film, "ended"); }
    return true;
};
// Select the incremental parser only for a top-level fragment, never a name inside a box.
// null means that a bounded prefix needs more bytes before it can be classified.
const fragmentedFilm = (bytes, complete = true) => {
    const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    for (let at = 0; at + 8 <= bytes.length;) {
        let size = view.getUint32(at), header = 8;
        if (size === 1) { if (at + 16 > bytes.length) return complete ? false : null; size = view.getUint32(at + 8) * 4294967296 + view.getUint32(at + 12); header = 16; }
        if (!Number.isSafeInteger(size) || size < header) return false;
        const kind = view.getUint32(at + 4);
        if (kind === 0x6d646174) return false;
        if (size > bytes.length - at) return complete ? false : null;
        if (kind === 0x6d6f6f66) return true;
        at += size;
    }
    return complete ? false : null;
};
const readFilm = (node, film) => {
    if (!film.reader || film.reading || film.input || film.inputPaused) return;
    const reader = film.reader, generation = film.generation;
    film.reading = true;
    reader.read().then(part => {
        if (film.generation !== generation || film.reader !== reader) return;
        film.reading = false;
        if (part.done) {
            film.reader = null; reader.releaseLock(); film.abort = null;
            film.loading = false; film.network = 1;
            updateFilm(node, film, native.video(node, 8));
        } else {
            film.input = part.value; film.inputOffset = 0;
            if (!film.inputPaused && (!film.paused || film.ready < 2)) pollFilm(node, film);
        }
    }).catch(() => { if (film.generation === generation && film.reader === reader) failFilm(node, film, 2); });
};
const pollFilm = (node, film) => {
    clearTimeout(film.timer); film.timer = 0;
    if (film.inputPaused) return;
    if (!film.opened || !updateFilm(node, film, native.video(node, 2))) return;
    for (let sent = 0; film.input && sent < 262144;) {
        const part = film.input.subarray(film.inputOffset, film.inputOffset + 65536), state = native.video(node, 7, part);
        if (!updateFilm(node, film, state)) return;
        film.inputOffset += state[8]; sent += state[8];
        if (film.inputOffset === film.input.length) {
            film.input = null; film.inputOffset = 0;
            if (!film.reader && !updateFilm(node, film, native.video(node, 8))) return;
        }
        if (state[8] < part.length || film.ended || film.paused && film.ready >= 2) break;
    }
    if (!film.ended && (!film.paused || film.ready < 2)) readFilm(node, film);
    if (!film.ended && (!film.paused || film.ready < 2)) film.timer = setTimeout(() => pollFilm(node, film), 16);
};
const openFilm = (node, film, bytes, streaming) => {
    const state = native.video(node, streaming ? 6 : 1, streaming ? undefined : bytes, film.muted ? 0 : film.volume);
    if (!state) { failFilm(node, film, 4); return; }
    film.opened = true; film.input = streaming ? bytes : null; film.inputOffset = 0;
    if (!updateFilm(node, film, state)) return;
    if (!film.paused && !updateFilm(node, film, native.video(node, 3))) return;
    pollFilm(node, film);
};
const loadFilm = (node, film) => {
    const wasLoaded = film.network !== 0;
    stopFilm(node, film);
    Object.assign(film, { source: "", position: 0, duration: NaN, width: 0, height: 0, ready: 0, paused: true, ended: false, error: null, network: 0, inputPaused: false });
    if (wasLoaded) filmEvent(node, film, "emptied");
    const reference = node.getAttribute("src") ?? node.querySelector("source[src]")?.getAttribute("src");
    if (!reference) return;
    film.source = native.resolve(reference) || reference; film.network = 2; film.loading = true;
    filmEvent(node, film, "loadstart");
    const generation = film.generation;
    if (!native.video(node, 0)) { film.loading = false; setTimeout(() => { if (film.generation === generation) failFilm(node, film, 4); }, 0); return; }
    const mediaSource = blobs.get(film.source);
    if (mediaSource instanceof MediaSource) {
        if (mediaSource[hidden].node) { setTimeout(() => { if (film.generation === generation) failFilm(node, film, 4); }, 0); return; }
        film.mediaSource = mediaSource; mediaSource[hidden].node = node;
        setTimeout(() => {
            if (film.generation !== generation || film.mediaSource !== mediaSource) return;
            mediaSource[hidden].state = "open";
            simple(mediaSource, "sourceopen");
        }, 0);
        return;
    }
    film.abort = new AbortController();
    fetch(film.source, { signal: film.abort.signal }).then(async response => {
        if (film.generation !== generation) return;
        if (!response.ok || !response.body) { failFilm(node, film, 2); return; }
        const reader = response.body.getReader(); film.reader = reader;
        reader.closed.catch(() => { if (film.generation === generation && film.reader === reader) failFilm(node, film, 2); });
        let bytes = new Uint8Array(0), probe = true, parts = [], length = 0;
        for (;;) {
            while (film.inputPaused && film.generation === generation && film.reader === reader) await new Promise(yes => { film.resumeInput = yes; });
            if (film.generation !== generation || film.reader !== reader) return;
            const part = await reader.read();
            while (film.inputPaused && film.generation === generation && film.reader === reader) await new Promise(yes => { film.resumeInput = yes; });
            if (film.generation !== generation || film.reader !== reader) return;
            if (part.done) {
                film.reader = null; reader.releaseLock(); film.abort = null;
                film.loading = false; film.network = 1;
                if (!probe) { bytes = new Uint8Array(length); let at = 0; for (const one of parts) { bytes.set(one, at); at += one.length; } }
                openFilm(node, film, bytes, fragmentedFilm(bytes)); return;
            }
            if (probe) {
                const needed = bytes.length + part.value.length;
                let joined = new Uint8Array(bytes.buffer);
                if (needed > joined.length) {
                    joined = new Uint8Array(Math.max(needed, Math.min(262144, Math.max(4096, joined.length * 2))));
                    joined.set(bytes);
                }
                joined.set(part.value, bytes.length); bytes = joined.subarray(0, needed);
                const fragmented = fragmentedFilm(bytes.subarray(0, 262144), false);
                if (fragmented) { openFilm(node, film, bytes, true); return; }
                if (fragmented === null && bytes.length < 262144) continue;
                parts = [bytes]; length = bytes.length; probe = false;
            } else {
                parts.push(part.value); length += part.value.length;
            }
        }
    }).catch(() => { if (film.generation === generation && !film.error) failFilm(node, film, 2); });
};
const videoMedia = {};
copy(videoMedia, media);
copy(videoMedia, {
    canPlayType(kind) {
        const type = /^\s*video\/mp4\s*(?:;\s*codecs\s*=\s*(?:"([^"]*)"|([^\s;"]+))\s*)?$/i.exec(String(kind));
        if (!type || !native.video(this, 0)) return "";
        const codecs = type[1] ?? type[2];
        // The host's presence does not guarantee a hardware decoder for this profile.
        if (codecs === undefined) return "maybe";
        const tracks = codecs.split(",").map(codec => codec.trim());
        const video = codec => /^(?:avc1(?:\.[0-9a-fA-F]{6})?|hvc1(?:\.[A-Za-z0-9]+)*)$/.test(codec);
        return tracks.some(video) && tracks.every(codec => video(codec) || codec === "mp4a.40.2") ? "maybe" : "";
    },
    load() { loadFilm(this, filmOf(this)); },
    play() {
        const film = filmOf(this);
        if (!film.source || film.ended) loadFilm(this, film);
        if (film.error || !film.source) return Promise.reject(new DOMException("There is no playable video", "NotSupportedError"));
        film.inputPaused = false; film.resumeInput?.(); film.resumeInput = null;
        const promise = new Promise((yes, no) => film.pending.push({ yes, no }));
        if (film.paused) { film.paused = false; filmEvent(this, film, "play"); }
        if (film.opened) { if (updateFilm(this, film, native.video(this, 3))) pollFilm(this, film); }
        return promise;
    },
    pause() {
        const film = filmOf(this);
        film.inputPaused = true;
        if (film.paused) return;
        film.paused = true; film.playing = false; rejectFilm(film, "AbortError");
        if (film.opened) updateFilm(this, film, native.video(this, 4));
        clearTimeout(film.timer); film.timer = 0;
        filmTimeUpdate(this, film, true); filmEvent(this, film, "pause");
    },
    get volume() { return filmOf(this).volume; }, set volume(value) {
        value = +value;
        if (!Number.isFinite(value)) throw new TypeError("Volume must be finite");
        if (value < 0 || value > 1) fail("IndexSizeError", "Volume must be between zero and one");
        const film = filmOf(this);
        if (film.volume === value) return;
        film.volume = value;
        if (film.opened) updateFilm(this, film, native.video(this, 2, undefined, this.muted ? 0 : value));
        setTimeout(() => simple(this, "volumechange"), 0);
    },
    get muted() { return filmOf(this).muted; }, set muted(value) {
        const film = filmOf(this);
        if (film.muted === !!value) return;
        film.muted = !!value;
        if (film.opened) updateFilm(this, film, native.video(this, 2, undefined, film.muted ? 0 : film.volume));
        setTimeout(() => simple(this, "volumechange"), 0);
    },
    get defaultMuted() { return this.hasAttribute("muted"); }, set defaultMuted(value) { if (value) this.setAttribute("muted", ""); else this.removeAttribute("muted"); },
    get paused() { return filmOf(this).paused; }, get duration() { return filmOf(this).duration; },
    get currentTime() { return filmOf(this).position; }, set currentTime(value) {
        value = +value;
        const film = filmOf(this);
        if (value === film.position) return;
        if (value !== 0) fail("NotSupportedError", "Seeking is not available");
        const paused = film.paused;
        loadFilm(this, film);
        film.paused = paused;
        film.seeking = true;
        filmEvent(this, film, "seeking");
    },
    get seeking() { return !!filmOf(this).seeking; },
    get currentSrc() { return filmOf(this).source; }, get videoWidth() { return filmOf(this).width; }, get videoHeight() { return filmOf(this).height; },
    get readyState() { return filmOf(this).ready; }, get networkState() { return filmOf(this).network; }, get ended() { return filmOf(this).ended; }, get error() { return filmOf(this).error; },
    setAttribute(name, value) { superSetAttribute.call(this, name, value); if (small(name) === "src") this.load(); },
    removeAttribute(name) { superRemoveAttribute.call(this, name); if (small(name) === "src") this.load(); }
});
const superSetAttribute = Element.prototype.setAttribute, superRemoveAttribute = Element.prototype.removeAttribute;
element("HTMLVideoElement", "video", "preload width height", "autoplay controls loop muted playsInline", "", "src poster", videoMedia); element("HTMLAudioElement", "audio", "preload", "autoplay controls loop muted", "", "src", media);
expose({ HTMLMediaElement: window.HTMLVideoElement, Audio: function (address) { const made = document.createElement("audio"); if (address) made.src = address; return made; } });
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
    get fonts() { return pageFonts; }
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
const xmlDocument = (text, kind) => {
    const part = native.readXml(text) ?? native.readXml("<parsererror><div>This is not well-formed XML</div></parsererror>"), root = part.firstElementChild, all = name => part.querySelectorAll(name);
    return { documentElement: root, nodeType: 9, nodeName: "#document", contentType: kind, defaultView: null, location: null, readyState: "complete", implementation: document.implementation, parentNode: null, firstElementChild: root, lastElementChild: root, childElementCount: 1,
        get childNodes() { return part.childNodes; }, get children() { return part.children; }, get firstChild() { return part.firstChild; }, get lastChild() { return part.lastChild; }, get textContent() { return null; }, get outerHTML() { return part.innerHTML ?? root.outerHTML; },
        querySelector: name => part.querySelector(name), querySelectorAll: all, getElementById: name => part.querySelector("#" + CSS.escape(name)), getElementsByTagName: name => native.element.getElementsByTagName.call(part, name), getElementsByTagNameNS: (space, name) => native.element.getElementsByTagName.call(part, name), getElementsByClassName: name => native.element.getElementsByClassName.call(part, name),
        createElement: name => native.readXml("<" + name + "/>").firstElementChild, createElementNS: (space, name) => document.createElementNS(space, name), createTextNode: text => document.createTextNode(text), createDocumentFragment: () => document.createDocumentFragment(), createComment: text => document.createComment(text), importNode: (node, isDeep) => node.cloneNode(isDeep), adoptNode: node => node };
};
class DOMParser { parseFromString(text, kind) { return /^(text\/xml|application\/xml|image\/svg\+xml)$/.test(kind) ? xmlDocument(String(text), kind) : partDocument(String(text)); } }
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
        if (isWeb && (!parts.hostname || /[\s<>^|%]/.test(parts.hostname) || (/[\[\]]/.test(parts.hostname) && !/^\[[0-9a-f:.]+\]$/i.test(parts.hostname)))) throw new TypeError("Invalid URL: " + address);
        define(this, hidden, { value: parts });
    }
    static canParse(address, base) { try { new URL(address, base); return true; } catch { return false; } } static parse(address, base) { try { return new URL(address, base); } catch { return null; } } static createObjectURL(blob) { if (!(blob instanceof Blob || blob instanceof MediaSource)) throw new TypeError("An object URL needs a Blob or MediaSource"); const name = "blob:" + location.origin + "/" + crypto.randomUUID(); blobs.set(name, blob); return name; } static revokeObjectURL(name) { blobs.delete(String(name)); }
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
    structuredClone: (value, options) => cloned(value, new Map(), window, movedOf(options))
});
const kindOf = value => Object.prototype.toString.call(value).slice(8, -1);
// A copy for somebody else, made of what is global there; what is in `moved` goes there itself.
const cloned = (value, seen, home = window, moved = []) => {
    if (typeof value === "function" || typeof value === "symbol") fail("DataCloneError", "That cannot be copied");
    if (typeof value !== "object" || value === null) return value;
    if (seen.has(value)) return seen.get(value);
    const keep = made => { seen.set(value, made); return made; }, kind = kindOf(value), again = one => cloned(one, seen, home, moved);
    if (kind === "Date") return keep(new home.Date(+value)); if (kind === "RegExp") return keep(new home.RegExp(value.source, value.flags));
    if (kind === "ArrayBuffer") { if (moved.includes(value)) return keep(home.ArrayBuffer.prototype.transfer.call(value)); const made = new home.ArrayBuffer(value.byteLength); new Uint8Array(made).set(new Uint8Array(value)); return keep(made); }
    if (ArrayBuffer.isView(value)) {
        const Kind = home[kind], count = kind === "DataView" ? value.byteLength : value.length;
        if (moved.includes(value.buffer) || seen.has(value.buffer)) { const place = value.byteOffset; return keep(new Kind(again(value.buffer), place, count)); }
        const bytes = new Uint8Array(value.buffer, value.byteOffset, value.byteLength), made = new home.ArrayBuffer(bytes.length); new Uint8Array(made).set(bytes); return keep(new Kind(made));
    }
    if (value instanceof Node) fail("DataCloneError", "An element cannot be copied");
    if (value instanceof Blob || value instanceof ImageBitmap || value instanceof ImageData || value instanceof WebAssembly.Module || moved.includes(value)) return value;
    if (kind === "Error") { const made = new (home[value.name] ?? home.Error)(value.message); if (value.stack) made.stack = value.stack; return keep(made); }
    if (kind === "Map") { const made = keep(new home.Map()); for (const [key, one] of [...value]) made.set(again(key), again(one)); return made; }
    if (kind === "Set") { const made = keep(new home.Set()); for (const one of [...value]) made.add(again(one)); return made; }
    if (kind === "Number" || kind === "String" || kind === "Boolean") return keep(new home[kind](value.valueOf()));
    const made = keep(Array.isArray(value) ? new home.Array(value.length) : new home.Object());
    for (const key of Object.keys(value)) made[key] = again(value[key]);
    return made;
};
const movedOf = options => [...(Array.isArray(options) || kindOf(options) === "Array" ? options : options?.transfer ?? [])];
const frameLength = 1000 / 60;      // milliseconds
let lastFrame = 0, frameEnd = 0;
native.setClock(isHeld => { // does one thing that is due; how long until the next, or -1. isHeld: what was drawn last has not been seen yet, so nothing is drawn for the next picture
    const now = performance.now();
    let next = null, nextNumber = 0;
    for (const [number, one] of timers) if (!next || one.moment < next.moment) { next = one; nextNumber = number; }
    // What was late when a picture was done comes before the next one, however late that is.
    if (!isHeld && frames.length && now - lastFrame >= frameLength - 0.5 && !(next && next.moment <= frameEnd)) { lastFrame = Math.max(lastFrame + frameLength, now - frameLength); const list = frames; frames = []; for (const one of list) try { one.call.call(window, now); } catch (problem) { report(problem); } frameEnd = performance.now(); return 0; }
    if (next && next.moment <= now) {
        if (next.isRepeated) next.moment = Math.max(now, next.moment + next.pause); else timers.delete(nextNumber);
        try { if (typeof next.call === "function") next.call.apply(window, next.values); else (0, eval)(String(next.call)); } catch (problem) { report(problem); }
        return 0;
    }
    return Math.min(next ? Math.ceil(next.moment - now) : Infinity, !isHeld && frames.length ? Math.max(0, Math.ceil(frameLength - 0.5 - (now - lastFrame))) : Infinity);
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
// Asks a server. Streaming callbacks keep the request until End or Error.
const ask = (method, address, headers, body, { isOpen = false, credentials = "same-origin", mode = "cors", cache = "default", isStreaming = false } = {}, done) => {
    const number = ++requestCount, url = new URL(address, document.baseURI);
    pending.set(number, done);
    if (url.protocol === "blob:" || url.protocol === "data:") {
        setTimeout(() => {
            if (!pending.delete(number)) return;
            if (url.protocol === "blob:") { const blob = blobs.get(address); if (blob instanceof Blob) done(200, address, "content-type: " + blob.type + "\r\n", blob[hidden]); else done(-1, address, "", null); return; }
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
    if (/^(no-store|reload|no-cache)$/.test(cache)) lines += "cache-control: no-cache\r\n";
    if (!native.fetch(number, method, url.href.replace(/#.*$/, ""), lines, body, isOpen, isSimple, credentials === "include", isStreaming && !!native.streamsFetch)) setTimeout(() => { if (pending.delete(number)) done(-1, address, "", null); }, 0);
    return number;
};
native.setAnswer((number, status, address, headers, bytes, phase = 0) => { const done = pending.get(number); if (!done) return; if (phase !== 1 && phase !== 2) pending.delete(number); done(status, address, headers, bytes, phase); });
const stopAsking = number => { if (pending.delete(number)) native.stopFetching(number); };
const headersOf = (lines, isOpen) => new Headers(lines.split("\r\n").filter(Boolean).map(line => { const mark = line.indexOf(":"); return [line.slice(0, mark), line.slice(mark + 1)]; }));
const bodyMembers = {
    get body() { const own = this[hidden]; if (!own.source && own.bytes) own.source = new ReadableStream({ start(controller) { controller.enqueue(own.bytes); controller.close(); } }); return own.source ?? null; }, get bodyUsed() { const own = this[hidden]; return own.isUsed || !!own.source?.[hidden]?.isUsed; },
    text() { return takeBody(this).then(bytes => new TextDecoder().decode(bytes)); }, json() { return this.text().then(JSON.parse); }, arrayBuffer() { return takeBody(this).then(bytes => bytes.slice().buffer); }, bytes() { return takeBody(this); }, blob() { return takeBody(this).then(bytes => new Blob([bytes], { type: this.headers.get("content-type") ?? "" })); }, formData() { return this.text().then(text => { const made = new FormData(); for (const [name, value] of new URLSearchParams(text)) made.append(name, value); return made; }); }
};
// All of a stream's pieces, one after the other.
const readAll = async stream => {
    const reader = stream.getReader(), parts = [];
    try { for (;;) { const { value, done } = await reader.read(); if (done) break; parts.push(typeof value === "string" ? new TextEncoder().encode(value) : value); } }
    finally { reader.releaseLock(); }
    return new Blob(parts)[hidden];
};
const takeBody = from => { const own = from[hidden]; if (from.bodyUsed || own.source?.locked) return Promise.reject(new TypeError("It was read already or is locked")); own.isUsed = true; const stream = from.body; return stream ? readAll(stream) : Promise.resolve(new Uint8Array(0)); };
const asBytes = body => typeof body === "string" ? new TextEncoder().encode(body) : body;
class Request {
    constructor(from, init = {}) {
        const other = from instanceof Request ? from : null, [body, kind] = init.body !== undefined ? bodyOf(init.body) : [other?.[hidden].bytes ?? null, null];
        this.url = other ? other.url : new URL(from, document.baseURI).href; this.method = (init.method ?? other?.method ?? "GET").replace(/^(get|post|put|delete|head|options)$/i, text => text.toUpperCase()); this.headers = new Headers(init.headers ?? other?.headers); this.mode = init.mode ?? other?.mode ?? "cors"; this.credentials = init.credentials ?? other?.credentials ?? "same-origin"; this.signal = init.signal ?? other?.signal ?? new AbortSignal(); this.redirect = init.redirect ?? "follow"; this.cache = init.cache ?? "default"; this.referrer = "about:client"; this.integrity = "";
        if (body !== null && /^(GET|HEAD)$/.test(this.method)) throw new TypeError("A request of that kind has nothing in it");
        if (kind && !this.headers.has("content-type")) this.headers.set("content-type", kind);
        define(this, hidden, { value: { bytes: asBytes(body), isUsed: false } });
    }
    clone() { if (this.bodyUsed || this.body?.locked) throw new TypeError("It was read already or is locked"); return new Request(this); }
}
class Response {
    constructor(body = null, init = {}) { const source = typeof body?.getReader === "function" ? body : null, [bytes, kind] = source ? [null, null] : bodyOf(body); this.status = init.status ?? 200; this.statusText = init.statusText ?? ""; this.headers = new Headers(init.headers); this.type = "default"; this.url = ""; this.redirected = false; if (kind && !this.headers.has("content-type")) this.headers.set("content-type", kind); define(this, hidden, { value: { bytes: asBytes(bytes), isUsed: false, source } }); }
    get ok() { return this.status >= 200 && this.status < 300; } clone() { const own = this[hidden]; if (this.bodyUsed || own.source?.locked) throw new TypeError("It was read already or is locked"); let from = own.bytes; if (own.source) [own.source, from] = own.source.tee(); const made = new Response(from, this); made.url = this.url; made.type = this.type; made.redirected = this.redirected; return made; }
    static json(value, init = {}) { const made = new Response(JSON.stringify(value), init); made.headers.set("content-type", "application/json"); return made; } static error() { const made = new Response(); made.status = 0; made.type = "error"; return made; } static redirect(address, status = 302) { return new Response(null, { status, headers: { location: address } }); }
}
copy(Request.prototype, bodyMembers); copy(Response.prototype, bodyMembers);
const fetch = (from, init) => new Promise((yes, no) => {
    const request = new Request(from, init), { signal } = request, isOpen = request.mode === "no-cors";
    if (signal.aborted) { no(signal.reason); return; }
    let controller = null, finishPull = null;
    const releasePull = () => { const finish = finishPull; finishPull = null; finish?.(); };
    const clean = () => signal.removeEventListener("abort", abort);
    const abort = () => { stopAsking(number); clean(); controller?.error(signal.reason); releasePull(); no(signal.reason); };
    const number = ask(request.method, request.url, request.headers, request[hidden].bytes, { isOpen, credentials: request.credentials, mode: request.mode, cache: request.cache, isStreaming: true }, (status, address, lines, bytes, phase = 0) => {
        if (status < 0 || phase === 4) { const problem = new TypeError("Failed to fetch " + request.url); clean(); controller?.error(problem); releasePull(); no(problem); return; }
        if (phase === 2) { controller?.enqueue(bytes); releasePull(); return; }
        if (phase === 3) { clean(); controller?.close(); releasePull(); return; }
        const hasBody = request.method !== "HEAD" && status !== 204 && status !== 205 && status !== 304 && !(isOpen && status === 0);
        const source = phase === 1 && hasBody ? new ReadableStream({
            start(own) { controller = own; },
            pull() { return new Promise(finish => { finishPull = finish; native.pullFetching(number); }); },
            cancel() { stopAsking(number); clean(); releasePull(); }
        }) : null;
        const answer = new Response(source); answer[hidden].bytes = hasBody && phase === 0 ? bytes : null;
        answer.status = status; answer.headers = headersOf(lines); answer.url = address; answer.redirected = address !== request.url.replace(/#.*$/, ""); answer.type = isOpen && status === 0 ? "opaque" : new URL(address).origin === location.origin ? "basic" : "cors";
        if (phase === 0 || !hasBody) { if (phase === 1) stopAsking(number); clean(); }
        yes(answer);
    });
    signal.addEventListener("abort", abort);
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

// MARK: Drawing on a <canvas>

const boardKey = keyFor("board"), sizeOfCanvas = { width: 300, height: 150 }, sizeMembers = {};
for (const side in sizeOfCanvas) define(sizeMembers, side, { configurable: true, enumerable: true, get() { const said = parseInt(this.getAttribute(side)); return said >= 0 ? said : sizeOfCanvas[side]; }, set(value) {
    value = String(Math.max(0, value | 0)); if (this.getAttribute(side) === value) native.clearBoard(this); else this.setAttribute(side, value); this[boardKey]?.[hidden]?.begin?.();
} });
const encodeBytes = bytes => { let text = ""; for (let index = 0; index < bytes.length; index += 8192) text += String.fromCharCode(...bytes.subarray(index, index + 8192)); return btoa(text); };
element("HTMLCanvasElement", "canvas", "", "", "", "", {
    getContext(kind, options) {
        const wanted = kind === "2d" ? "2d" : /^(experimental-)?webgl$/.test(kind) ? "webgl" : kind === "webgl2" ? kind : null, own = this[boardKey];
        if (!wanted) return null;
        if (own) return own[hidden].kind === wanted ? own : null;
        const made = wanted === "2d" ? native.openBoard(this) ? new CanvasRenderingContext2D(hidden, this, options) : null : makeGlContext(this, wanted, options ?? {});
        if (made) define(this, boardKey, { value: made });
        return made;
    },
    toDataURL() { const file = this.width && this.height ? native.pictureFile(this) : null; return file ? "data:image/png;base64," + encodeBytes(file) : "data:,"; },
    toBlob(call) { const file = this.width && this.height ? native.pictureFile(this) : null; setTimeout(() => call(file ? new Blob([file], { type: "image/png" }) : null), 0); },
    captureStream() { fail("NotSupportedError", "There are no films here"); }
});
copy(protos.canvas, sizeMembers);

class ImageData {
    constructor(from, width, height) {
        const isGiven = typeof from === "object", wide = isGiven ? width : from, high = isGiven ? height ?? from.length / 4 / width : width;
        if (!(wide >= 1) || !(high >= 1)) fail("IndexSizeError", "It has no size");
        if (isGiven && from.length !== wide * high * 4) fail("InvalidStateError", "The numbers are not as many as the pixels need");
        for (const [name, value] of Object.entries({ width: wide | 0, height: high | 0, data: isGiven ? from : new Uint8ClampedArray((wide | 0) * (high | 0) * 4), colorSpace: "srgb" })) define(this, name, { value, enumerable: true });
    }
}
class ImageBitmap { constructor(key, canvas) { if (key !== hidden) throw new TypeError("Illegal constructor"); define(this, hidden, { writable: true, value: canvas }); } get width() { return this[hidden]?.width ?? 0; } get height() { return this[hidden]?.height ?? 0; } close() { this[hidden] = null; } }
const drawable = from => from instanceof ImageBitmap ? from[hidden] : from, sizeOfDrawable = from => [from.naturalWidth ?? from.width ?? 0, from.naturalHeight ?? from.height ?? 0];
const createImageBitmap = async (from, ...more) => {
    const options = typeof more.at(-1) === "object" ? more.pop() ?? {} : {}, whole = document.createElement("canvas");
    if (from instanceof Blob) { if (!native.readFile(whole, from[hidden])) { const text = new TextDecoder().decode(from[hidden].subarray(0, 300)); if (!/<svg/.test(text)) fail("InvalidStateError", "It is not a picture"); const image = new Image(); image.src = "data:image/svg+xml;base64," + encodeBytes(from[hidden]); await image.decode(); return createImageBitmap(image, ...more, options); } }
    else if (from instanceof ImageData) { whole.width = from.width; whole.height = from.height; whole.getContext("2d").putImageData(from, 0, 0); }
    else { [whole.width, whole.height] = sizeOfDrawable(from); whole.getContext("2d").drawImage(from, 0, 0); }
    const [x = 0, y = 0, width = whole.width, height = whole.height] = more, isTurned = options.imageOrientation === "flipY", wide = options.resizeWidth ?? width, high = options.resizeHeight ?? height;
    if (!x && !y && width === whole.width && height === whole.height && wide === width && high === height && !isTurned) return new ImageBitmap(hidden, whole);
    const part = document.createElement("canvas"); part.width = wide; part.height = high;
    const pen = part.getContext("2d"); if (isTurned) pen.setTransform(1, 0, 0, -1, 0, high); pen.drawImage(whole, x, y, width, height, 0, 0, wide, high);
    return new ImageBitmap(hidden, part);
};

// Paths. The places in one are where they are drawn: `to` is what makes them of what the page says.
const joinedMatrix = (one, other) => [one[0] * other[0] + one[2] * other[1], one[1] * other[0] + one[3] * other[1], one[0] * other[2] + one[2] * other[3], one[1] * other[2] + one[3] * other[3], one[0] * other[4] + one[2] * other[5] + one[4], one[1] * other[4] + one[3] * other[5] + one[5]];
const areNumbers = (...values) => values.every(Number.isFinite);
const pathMembers = {
    moveTo(x, y) { if (!areNumbers(+x, +y)) return; const own = this[hidden]; own.add(0, +x, +y); own.start = own.here = [+x, +y]; },
    lineTo(x, y) { const own = this[hidden]; if (!own.here) { this.moveTo(x, y); return; } if (!areNumbers(+x, +y)) return; own.add(1, +x, +y); own.here = [+x, +y]; },
    bezierCurveTo(a, b, c, d, x, y) { const own = this[hidden]; if (!areNumbers(+a, +b, +c, +d, +x, +y)) return; if (!own.here) this.moveTo(a, b); own.add(2, +a, +b, +c, +d, +x, +y); own.here = [+x, +y]; },
    quadraticCurveTo(a, b, x, y) { const own = this[hidden]; if (!own.here) this.moveTo(a, b); const [fromX, fromY] = own.here; this.bezierCurveTo(fromX + (a - fromX) * 2 / 3, fromY + (b - fromY) * 2 / 3, +x + (a - x) * 2 / 3, +y + (b - y) * 2 / 3, x, y); },
    closePath() { const own = this[hidden]; if (!own.here) return; own.add(3); own.here = own.start; },
    rect(x, y, width, height) { x = +x; y = +y; width = +width; height = +height; if (!areNumbers(x, y, width, height)) return; this.moveTo(x, y); this.lineTo(x + width, y); this.lineTo(x + width, y + height); this.lineTo(x, y + height); this.closePath(); },
    roundRect(x, y, width, height, radii = 0) {
        const list = (Array.isArray(radii) ? radii : [radii]).map(one => typeof one === "object" ? one.x ?? 0 : +one), [a, b = a, c = a, d = b] = list, least = Math.min(1, ...[[width, a + b], [width, c + d], [height, b + c], [height, a + d]].map(([side, sum]) => sum ? Math.abs(side) / sum : 1)), [p, q, r, s] = [a, b, c, d].map(one => one * least);
        this.moveTo(x + p, y); this.lineTo(x + width - q, y); this.arcTo(x + width, y, x + width, y + q, q); this.lineTo(x + width, y + height - r); this.arcTo(x + width, y + height, x + width - r, y + height, r); this.lineTo(x + s, y + height); this.arcTo(x, y + height, x, y + height - s, s); this.lineTo(x, y + p); this.arcTo(x, y, x + p, y, p); this.closePath();
    },
    arc(x, y, radius, start, end, isBack = false) { this.ellipse(x, y, radius, radius, 0, start, end, isBack); },
    ellipse(x, y, wide, high, turn, start, end, isBack = false) {
        if (!areNumbers(+x, +y, +wide, +high, +turn, +start, +end)) return;
        if (wide < 0 || high < 0) fail("IndexSizeError", "A radius is negative");
        const whole = 2 * Math.PI, cos = Math.cos(turn), sin = Math.sin(turn), at = angle => { const a = wide * Math.cos(angle), b = high * Math.sin(angle); return [x + a * cos - b * sin, y + a * sin + b * cos]; }, along = angle => { const a = -wide * Math.sin(angle), b = high * Math.cos(angle); return [a * cos - b * sin, a * sin + b * cos]; };
        let sweep = isBack ? start - end : end - start; sweep = sweep >= whole ? whole : (sweep % whole + whole) % whole; if (isBack) sweep = -sweep;
        const [firstX, firstY] = at(start); if (this[hidden].here) this.lineTo(firstX, firstY); else this.moveTo(firstX, firstY);
        const steps = Math.ceil(Math.abs(sweep) / (Math.PI / 2) - 1e-9), step = sweep / steps, bend = 4 / 3 * Math.tan(step / 4);
        for (let index = 0; index < steps; index++) { const from = start + index * step, to = from + step, [px, py] = at(from), [qx, qy] = at(to), [dx, dy] = along(from), [ex, ey] = along(to); this.bezierCurveTo(px + dx * bend, py + dy * bend, qx - ex * bend, qy - ey * bend, qx, qy); }
    },
    arcTo(x1, y1, x2, y2, radius) {
        if (!this[hidden].here) this.moveTo(x1, y1);
        const [x0, y0] = this[hidden].here, ax = x0 - x1, ay = y0 - y1, bx = x2 - x1, by = y2 - y1, a = Math.hypot(ax, ay), b = Math.hypot(bx, by), cross = ax * by - ay * bx;
        if (radius < 0) fail("IndexSizeError", "A radius is negative");
        if (!a || !b || !radius || Math.abs(cross) < 1e-9 * a * b) { this.lineTo(x1, y1); return; }
        const half = Math.acos(Math.max(-1, Math.min(1, (ax * bx + ay * by) / (a * b)))) / 2, far = radius / Math.tan(half), fromX = x1 + ax / a * far, fromY = y1 + ay / a * far, toX = x1 + bx / b * far, toY = y1 + by / b * far, side = cross > 0 ? 1 : -1;
        const middleX = fromX - ay / a * radius * side, middleY = fromY + ax / a * radius * side;
        this.arc(middleX, middleY, radius, Math.atan2(fromY - middleY, fromX - middleX), Math.atan2(toY - middleY, toX - middleX), cross > 0);
    }
};
const makePath = own => { own.list = []; own.here = own.start = null; own.matrix ??= [1, 0, 0, 1, 0, 0]; own.add = (kind, ...numbers) => { const m = own.matrix; own.list.push(kind); for (let index = 0; index < numbers.length; index += 2) own.list.push(m[0] * numbers[index] + m[2] * numbers[index + 1] + m[4], m[1] * numbers[index] + m[3] * numbers[index + 1] + m[5]); }; return own; };
const movedPath = (list, m) => { const made = []; for (let index = 0; index < list.length;) { const kind = list[index++], count = kind === 2 ? 6 : kind === 3 ? 0 : 2; made.push(kind); for (let end = index + count; index < end; index += 2) made.push(m[0] * list[index] + m[2] * list[index + 1] + m[4], m[1] * list[index] + m[3] * list[index + 1] + m[5]); } return made; };
class Path2D {
    constructor(from) {
        define(this, hidden, { value: makePath({}) });
        if (from instanceof Path2D) this.addPath(from); else if (from !== undefined) readPathText(this, String(from));
    }
    addPath(path, matrix) { this[hidden].list.push(...movedPath(path[hidden].list, matrix ? [matrix.a ?? 1, matrix.b ?? 0, matrix.c ?? 0, matrix.d ?? 1, matrix.e ?? 0, matrix.f ?? 0] : [1, 0, 0, 1, 0, 0])); this[hidden].here = path[hidden].here; this[hidden].start = path[hidden].start; }
}
give(Path2D.prototype, pathMembers);
const readPathText = (path, text) => { // as in an SVG
    let x = 0, y = 0, bendX = 0, bendY = 0, before = "", startX = 0, startY = 0;
    for (const [, letter, rest] of text.matchAll(/([MmLlHhVvCcSsQqTtAaZz])([^MmLlHhVvCcSsQqTtAaZz]*)/g)) {
        const kind = letter.toUpperCase(), isBeside = letter !== kind, size = { M: 2, L: 2, H: 1, V: 1, C: 6, S: 4, Q: 4, T: 2, A: 7, Z: 0 }[kind];
        const numbers = (kind === "A" ? rest.replace(/([-+.\d]+(?:e[-+]?\d+)?[\s,]+[-+.\d]+(?:e[-+]?\d+)?[\s,]+[-+.\d]+(?:e[-+]?\d+)?)[\s,]+([01])[\s,]*([01])/gi, "$1 $2 $3 ") : rest).match(/[-+]?(?:\d+\.?\d*|\.\d+)(?:e[-+]?\d+)?/gi)?.map(Number) ?? [];
        if (!size) { path.closePath(); x = startX; y = startY; before = "Z"; continue; }
        for (let at = 0; at + size <= numbers.length; at += size) {
            const n = numbers.slice(at, at + size), ox = isBeside ? x : 0, oy = isBeside ? y : 0;
            if (kind === "H") { x = ox + n[0]; path.lineTo(x, y); } else if (kind === "V") { y = oy + n[0]; path.lineTo(x, y); }
            else if (kind === "M" || kind === "L") { x = ox + n[0]; y = oy + n[1]; if (kind === "M" && !at) { path.moveTo(x, y); startX = x; startY = y; } else path.lineTo(x, y); }
            else if (kind === "C" || kind === "S") { const isShort = kind === "S", a = isShort ? /[CS]/.test(before) ? 2 * x - bendX : x : ox + n[0], b = isShort ? /[CS]/.test(before) ? 2 * y - bendY : y : oy + n[1], m = isShort ? n : n.slice(2); bendX = ox + m[0]; bendY = oy + m[1]; x = ox + m[2]; y = oy + m[3]; path.bezierCurveTo(a, b, bendX, bendY, x, y); }
            else if (kind === "Q" || kind === "T") { if (kind === "Q") { bendX = ox + n[0]; bendY = oy + n[1]; } else { bendX = /[QT]/.test(before) ? 2 * x - bendX : x; bendY = /[QT]/.test(before) ? 2 * y - bendY : y; } x = ox + n.at(-2); y = oy + n.at(-1); path.quadraticCurveTo(bendX, bendY, x, y); }
            else { // an arc, from its ends to its middle
                const toX = ox + n[5], toY = oy + n[6], turn = n[2] * Math.PI / 180, cos = Math.cos(turn), sin = Math.sin(turn), dx = (x - toX) / 2, dy = (y - toY) / 2; let wide = Math.abs(n[0]), high = Math.abs(n[1]);
                if (!wide || !high) path.lineTo(toX, toY); else {
                    const px = cos * dx + sin * dy, py = cos * dy - sin * dx, over = Math.sqrt(px * px / wide / wide + py * py / high / high); if (over > 1) { wide *= over; high *= over; }
                    const down = wide * wide * py * py + high * high * px * px, off = Math.sqrt(Math.max(0, wide * wide * high * high / down - 1)) * (n[3] === n[4] ? -1 : 1), cx = off * wide * py / high, cy = -off * high * px / wide;
                    path.ellipse(cos * cx - sin * cy + (x + toX) / 2, sin * cx + cos * cy + (y + toY) / 2, wide, high, turn, Math.atan2((py - cy) / high, (px - cx) / wide), Math.atan2((-py - cy) / high, (-px - cx) / wide), !n[4]);
                }
                x = toX; y = toY;
            }
            before = kind;
        }
    }
};

class CanvasGradient { constructor(key, kind, numbers) { if (key !== hidden) throw new TypeError("Illegal constructor"); define(this, hidden, { value: { kind, numbers, stops: [] } }); } addColorStop(place, color) { const own = native.colorOf(String(color)); if (!(place >= 0 && place <= 1)) fail("IndexSizeError", "The place of a color is from 0 to 1"); if (own < 0) fail("SyntaxError", "'" + color + "' is not a color"); const { stops } = this[hidden]; let at = stops.length; while (at && stops[at - 1][0] > place) at--; stops.splice(at, 0, [+place, own]); } }
class CanvasPattern { constructor(key, node, repeat) { if (key !== hidden) throw new TypeError("Illegal constructor"); define(this, hidden, { value: { node, repeat, matrix: [1, 0, 0, 1, 0, 0] } }); } setTransform(m = {}) { this[hidden].matrix = [m.a ?? 1, m.b ?? 0, m.c ?? 0, m.d ?? 1, m.e ?? 0, m.f ?? 0]; } }
class TextMetrics {}
const colorText = color => { const [alpha, red, green, blue] = [color / 16777216 & 255, color >> 16 & 255, color >> 8 & 255, color & 255]; return alpha === 255 ? "#" + [red, green, blue].map(one => one.toString(16).padStart(2, "0")).join("") : "rgba(" + [red, green, blue, Math.round(alpha / 255 * 1000) / 1000].join(", ") + ")"; };
const usualBoard = () => ({ fill: "#000000", stroke: "#000000", fillColor: 0xFF000000, strokeColor: 0xFF000000, alpha: 1, how: "source-over", width: 1, cap: "butt", join: "miter", miter: 10, dashes: [], dashOffset: 0, font: "10px sans-serif", fontNumbers: null, align: "start", baseline: "alphabetic", isSmooth: true, shadowColor: "rgba(0, 0, 0, 0)", shadowInk: 0, shadowBlur: 0, shadowX: 0, shadowY: 0, matrix: [1, 0, 0, 1, 0, 0] });
const readFontText = text => { const found = /^\s*(.*?)(\d*\.?\d+)(px|pt|em|rem|%)(?:\s*\/\s*[\w.%]+)?\s+(.+)$/i.exec(text); if (!found) return null; const words = small(found[1]).split(/\s+/), weight = words.map(one => ({ bold: 700, bolder: 700, lighter: 300 })[one] ?? (/^\d+$/.test(one) ? +one : 0)).find(Boolean) ?? 400; return [found[2] * ({ pt: 4 / 3, em: 10, rem: 16, "%": 0.1 }[small(found[3])] ?? 1), weight, words.some(one => /^(italic|oblique)$/.test(one)) ? 1 : 0, native.familyOf(found[4])]; };
// The page's own fonts are fetched when something is written in them, or when a script asks for them here.
const whenFontsAre = isComing => new Promise(yes => { const last = performance.now() + 10000, look = () => { if (isComing() && performance.now() < last) startTimer(look, 10, false, []); else yes(); }; look(); });
const stateOfFont = (font, text) => { const numbers = readFontText(String(font)); if (!numbers) fail("SyntaxError", "That is not a font"); return native.askForFont(String(text) || " ", numbers); };
const pageFonts = {
    async load(font, text = " ") { stateOfFont(font, text); await whenFontsAre(() => stateOfFont(font, text) === 1); return stateOfFont(font, text) === 2 ? [{ family: /(?:px|pt|em|%)\S*\s+["']?([^,"']+)/i.exec(font)?.[1].trim() ?? "", status: "loaded" }] : []; }, check: (font, text = " ") => stateOfFont(font, text) !== 1,
    get ready() { return whenFontsAre(() => native.askForFont() === 1).then(() => pageFonts); }, get status() { return native.askForFont() === 1 ? "loading" : "loaded"; }, add() { return this; }, delete: () => false, clear() {}, has: () => false, addEventListener() {}, removeEventListener() {}, forEach() {}, size: 0, [Symbol.iterator]: () => [][Symbol.iterator]()
};
class CanvasRenderingContext2D {
    constructor(key, canvas, options) {
        if (key !== hidden) throw new TypeError("Illegal constructor");
        const own = { kind: "2d", options: { alpha: true, colorSpace: "srgb", desynchronized: false, willReadFrequently: false, ...options } };
        own.begin = () => { own.now = usualBoard(); own.kept = []; own.matrix = own.now.matrix; makePath(own); };
        own.begin();
        define(this, "canvas", { value: canvas, enumerable: true }); define(this, hidden, { value: own });
    }
    getContextAttributes() { return { ...this[hidden].options }; } isContextLost() { return false; }
    save() { const own = this[hidden]; own.kept.push({ ...own.now }); native.keepBoard(this.canvas, true); }
    restore() { const own = this[hidden], before = own.kept.pop(); if (!before) return; own.now = before; own.matrix = before.matrix; native.keepBoard(this.canvas, false); }
    reset() { native.clearBoard(this.canvas); this[hidden].begin(); }
    beginPath() { const own = this[hidden]; own.list = []; own.here = own.start = null; }
    get fillStyle() { return this[hidden].now.fill; } set fillStyle(value) { inkOf(this, "fill", value); } get strokeStyle() { return this[hidden].now.stroke; } set strokeStyle(value) { inkOf(this, "stroke", value); }
    get font() { return this[hidden].now.font; } set font(text) { const numbers = readFontText(String(text)); if (numbers) { this[hidden].now.font = String(text).trim(); this[hidden].now.fontNumbers = numbers; } }
    get shadowColor() { return this[hidden].now.shadowColor; } set shadowColor(text) { const color = native.colorOf(String(text)); if (color >= 0) { this[hidden].now.shadowInk = color; this[hidden].now.shadowColor = colorText(color); } }
    getTransform() { return new DOMMatrix(this[hidden].now.matrix.slice()); }
    setTransform(a = 1, b = 0, c = 0, d = 1, e = 0, f = 0) { useMatrix(this, typeof a === "object" && a ? [a.a ?? 1, a.b ?? 0, a.c ?? 0, a.d ?? 1, a.e ?? 0, a.f ?? 0] : [+a, +b, +c, +d, +e, +f]); } resetTransform() { useMatrix(this, [1, 0, 0, 1, 0, 0]); }
    transform(a, b, c, d, e, f) { useMatrix(this, joinedMatrix(this[hidden].now.matrix, [+a, +b, +c, +d, +e, +f])); } translate(x, y) { this.transform(1, 0, 0, 1, x, y); } scale(x, y) { this.transform(x, 0, 0, y, 0, 0); } rotate(angle) { const cos = Math.cos(angle), sin = Math.sin(angle); this.transform(cos, sin, -sin, cos, 0, 0); }
    fill(path, rule) { if (typeof path === "string") { rule = path; path = null; } paintShape(this, pathOf(this, path), false, rule === "evenodd"); }
    stroke(path) { paintShape(this, pathOf(this, path), true); }
    clip(path, rule) { if (typeof path === "string") { rule = path; path = null; } native.clipBoard(this.canvas, pathOf(this, path), this[hidden].now.matrix, null, rule === "evenodd"); }
    fillRect(x, y, width, height) { paintShape(this, boxPath(this, +x, +y, +width, +height), false); } strokeRect(x, y, width, height) { paintShape(this, boxPath(this, +x, +y, +width, +height), true); }
    clearRect(x, y, width, height) { native.drawBoard(this.canvas, boxPath(this, +x, +y, +width, +height), this[hidden].now.matrix, null, false, [0, 0xFF000000, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1, 0, 0], 1, "destination-out", null); }
    isPointInPath(path, x, y, rule) { if (typeof path !== "object") { rule = y; y = x; x = path; path = null; } return isInPath(pathOf(this, path), +x, +y, rule === "evenodd"); } isPointInStroke() { return false; }
    fillText(text, x, y, most) { paintText(this, text, x, y, most, false); } strokeText(text, x, y, most) { paintText(this, text, x, y, most, true); }
    measureText(text) {
        text = String(text).replace(/[\t\n\f\r]/g, " ");
        const [width, ascent, descent] = native.measureText(text, fontOf(this)), [left, up] = placeOfText(this, width, ascent, descent), [first, top, last, bottom] = native.inkOfText(text, fontOf(this));
        return Object.assign(new TextMetrics(), { width, actualBoundingBoxLeft: -left - first, actualBoundingBoxRight: last + left, actualBoundingBoxAscent: -top - up, actualBoundingBoxDescent: bottom + up, fontBoundingBoxAscent: ascent - up, fontBoundingBoxDescent: descent + up, alphabeticBaseline: -up, emHeightAscent: ascent - up, emHeightDescent: descent + up });
    }
    createLinearGradient(x0, y0, x1, y1) { return new CanvasGradient(hidden, 1, [+x0, +y0, +x1, +y1, 0, 0]); } createRadialGradient(x0, y0, r0, x1, y1, r1) { if (r0 < 0 || r1 < 0) fail("IndexSizeError", "A radius is negative"); return new CanvasGradient(hidden, 2, [+x0, +y0, +r0, +x1, +y1, +r1]); } createConicGradient(start, x, y) { return new CanvasGradient(hidden, 2, [+x, +y, 0, +x, +y, 1e6]); }
    createPattern(from, repeat) { const kind = { "": 3, repeat: 3, "repeat-x": 1, "repeat-y": 2, "no-repeat": 0 }[repeat ?? ""]; if (kind === undefined) fail("SyntaxError", "It does not repeat like that"); return new CanvasPattern(hidden, drawable(from), kind); }
    drawImage(from, ...n) {
        const node = drawable(from); if (!native.isNode(node)) throw new TypeError("That cannot be drawn");
        const [width, height] = sizeOfDrawable(node); if (!width || !height) { if (node instanceof HTMLCanvasElement) fail("InvalidStateError", "The canvas is empty"); return; }
        n = n.map(Number); let [sx, sy, sw, sh, x, y, w, h] = n.length >= 8 ? n : n.length >= 4 ? [0, 0, width, height, ...n] : [0, 0, width, height, n[0], n[1], width, height];
        if (!areNumbers(sx, sy, sw, sh, x, y, w, h) || !sw || !sh) return;
        if (sw < 0) { sx += sw; sw = -sw; } if (sh < 0) { sy += sh; sh = -sh; }
        const own = this[hidden].now, matrix = joinedMatrix(own.matrix, [w / sw, 0, 0, h / sh, x - sx * w / sw, y - sy * h / sh]), left = Math.max(0, sx), top = Math.max(0, sy), right = Math.min(width, sx + sw), bottom = Math.min(height, sy + sh);
        if (left >= right || top >= bottom) return;
        const paint = [3, 0, left, top, right, bottom, 0, 0, ...matrix, 4, own.isSmooth ? 0 : 1];
        native.drawBoard(this.canvas, movedPath([0, left, top, 1, right, top, 1, right, bottom, 1, left, bottom, 3], matrix), own.matrix, null, false, paint, own.alpha, own.how, node);
    }
    createImageData(width, height) { return typeof width === "object" ? new ImageData(width.width, width.height) : new ImageData(Math.abs(width), Math.abs(height)); }
    getImageData(x, y, width, height) { if (width < 0) { x += width; width = -width; } if (height < 0) { y += height; height = -height; } const bytes = native.readBoard(this.canvas, x, y, width, height); return new ImageData(new Uint8ClampedArray(bytes.buffer), width | 0, height | 0); }
    putImageData(from, x, y, left = 0, top = 0, width = from.width, height = from.height) { native.writeBoard(this.canvas, from.data, from.width, from.height, x, y, left, top, width, height); }
    setLineDash(list) { list = [...list].map(Number); if (list.some(one => !(one >= 0))) return; this[hidden].now.dashes = list.length & 1 ? [...list, ...list] : list; } getLineDash() { return this[hidden].now.dashes.slice(); }
    drawFocusIfNeeded() {}
}
give(CanvasRenderingContext2D.prototype, pathMembers);
for (const [name, key, accepts] of [["globalAlpha", "alpha", value => value >= 0 && value <= 1], ["lineWidth", "width", value => value > 0 && value < Infinity], ["miterLimit", "miter", value => value > 0 && value < Infinity], ["lineDashOffset", "dashOffset", Number.isFinite], ["shadowBlur", "shadowBlur", value => value >= 0], ["shadowOffsetX", "shadowX", Number.isFinite], ["shadowOffsetY", "shadowY", Number.isFinite]])
    define(CanvasRenderingContext2D.prototype, name, { configurable: true, enumerable: true, get() { return this[hidden].now[key]; }, set(value) { value = +value; if (accepts(value)) this[hidden].now[key] = value; } });
for (const [name, key, known] of [["globalCompositeOperation", "how", "source-over source-in source-out source-atop destination-over destination-in destination-out destination-atop xor lighter copy multiply screen overlay darken lighten hard-light difference exclusion color-dodge color-burn soft-light hue saturation color luminosity"], ["lineCap", "cap", "butt round square"], ["lineJoin", "join", "miter round bevel"], ["textAlign", "align", "start end left right center"], ["textBaseline", "baseline", "alphabetic top hanging middle ideographic bottom"]])
    define(CanvasRenderingContext2D.prototype, name, { configurable: true, enumerable: true, get() { return this[hidden].now[key]; }, set(value) { if (known.split(" ").includes(value)) this[hidden].now[key] = value; } });
define(CanvasRenderingContext2D.prototype, "imageSmoothingEnabled", { configurable: true, enumerable: true, get() { return this[hidden].now.isSmooth; }, set(value) { this[hidden].now.isSmooth = !!value; } });
const useMatrix = (pen, matrix) => { if (!areNumbers(...matrix)) return; const own = pen[hidden], before = own.now.matrix, size = matrix[0] * matrix[3] - matrix[1] * matrix[2]; own.now.matrix = own.matrix = matrix; if (own.here && size) { const back = (m, [x, y]) => { const px = before[0] * x + before[2] * y + before[4] - m[4], py = before[1] * x + before[3] * y + before[5] - m[5]; return [(m[3] * px - m[2] * py) / size, (m[0] * py - m[1] * px) / size]; }; own.here = back(matrix, own.here); own.start = back(matrix, own.start); } };
const inkOf = (pen, name, value) => { const { now } = pen[hidden]; if (value instanceof CanvasGradient || value instanceof CanvasPattern) { now[name] = value; return; } const color = native.colorOf(String(value)); if (color >= 0) { now[name] = colorText(color); now[name + "Color"] = color; } };
const pathOf = (pen, path) => path instanceof Path2D ? movedPath(path[hidden].list, pen[hidden].now.matrix) : pen[hidden].list;
const boxPath = (pen, x, y, width, height) => areNumbers(x, y, width, height) ? movedPath([0, x, y, 1, x + width, y, 1, x + width, y + height, 1, x, y + height, 3], pen[hidden].now.matrix) : [];
const paintOf = (now, name) => {
    const ink = now[name];
    if (ink instanceof CanvasGradient) { const { kind, numbers, stops } = ink[hidden]; return [[kind, 0, ...numbers, ...now.matrix, ...stops.flat()], null]; }
    if (ink instanceof CanvasPattern) { const { node, repeat, matrix } = ink[hidden], [width, height] = sizeOfDrawable(node); return [[3, 0, 0, 0, width, height, 0, 0, ...joinedMatrix(now.matrix, matrix), repeat, now.isSmooth ? 0 : 1], node]; }
    return [[0, now[name + "Color"], 0, 0, 0, 0, 0, 0, 1, 0, 0, 1, 0, 0], null];
};
const penOf = now => [now.width, now.miter, ["butt", "round", "square"].indexOf(now.cap), ["miter", "round", "bevel"].indexOf(now.join), now.dashOffset, ...now.dashes];
const paintShape = (pen, shape, isLine, isEvenOdd = false) => {
    const { now } = pen[hidden], line = isLine ? penOf(now) : null;
    if (now.shadowInk / 16777216 >= 1 && (now.shadowX || now.shadowY || now.shadowBlur)) { // a soft one is several, each weaker
        const steps = now.shadowBlur > 0 ? 3 : 0, all = (2 * steps + 1) ** 2, spread = now.shadowBlur / 2 / Math.max(1, steps);
        for (let x = -steps; x <= steps; x++) for (let y = -steps; y <= steps; y++) { const shift = [1, 0, 0, 1, now.shadowX + x * spread, now.shadowY + y * spread]; native.drawBoard(pen.canvas, typeof shape[0] === "string" ? shape : movedPath(shape, shift), joinedMatrix(shift, now.matrix), line, isEvenOdd, [0, now.shadowInk, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1, 0, 0], now.alpha * (steps ? 1.6 / all : 1), now.how, null); }
    }
    const [paint, node] = paintOf(now, isLine ? "stroke" : "fill");
    native.drawBoard(pen.canvas, shape, now.matrix, line, isEvenOdd, paint, now.alpha, now.how, node);
};
const fontOf = pen => pen[hidden].now.fontNumbers ??= [10, 400, 0, native.familyOf("sans-serif")];
const placeOfText = (pen, width, ascent, descent) => { const { align, baseline } = pen[hidden].now; return [align === "center" ? -width / 2 : align === "right" || align === "end" ? -width : 0, { top: ascent, hanging: ascent * 0.8, middle: (ascent - descent) / 2, ideographic: -descent, bottom: -descent }[baseline] ?? 0]; };
const paintText = (pen, text, x, y, most, isLine) => {
    text = String(text).replace(/[\t\n\f\r]/g, " "); if (!text || !areNumbers(+x, +y)) return;
    const font = fontOf(pen), [width, ascent, descent] = native.measureText(text, font), stretch = most > 0 && width > most ? most / width : 1, [left, up] = placeOfText(pen, width * stretch, ascent, descent);
    paintShape(pen, [text, +x + left, +y + up, stretch, ...font], isLine);
};
const isInPath = (list, x, y, isEvenOdd) => {
    let winding = 0, here = [0, 0], start = here;
    const side = (from, to) => { if ((from[1] <= y) !== (to[1] <= y) && (x < from[0] + (y - from[1]) / (to[1] - from[1]) * (to[0] - from[0]))) winding += to[1] > from[1] ? 1 : -1; };
    for (let index = 0; index < list.length;) {
        const kind = list[index++];
        if (kind === 0) { side(here, start); here = start = [list[index], list[index + 1]]; index += 2; } else if (kind === 3) { side(here, start); here = start; }
        else if (kind === 1) { const to = [list[index], list[index + 1]]; side(here, to); here = to; index += 2; }
        else { const [a, b, c, d, e, f] = list.slice(index, index += 6), [px, py] = here; let before = here; for (let step = 1; step <= 16; step++) { const t = step / 16, s = 1 - t, to = [s * s * s * px + 3 * s * s * t * a + 3 * s * t * t * c + t * t * t * e, s * s * s * py + 3 * s * s * t * b + 3 * s * t * t * d + t * t * t * f]; side(before, to); before = to; } here = [e, f]; }
    }
    side(here, start);
    return isEvenOdd ? (winding & 1) === 1 : winding !== 0;
};
expose({ ImageData, ImageBitmap, createImageBitmap, Path2D, CanvasGradient, CanvasPattern, CanvasRenderingContext2D, TextMetrics });

// WebGL. GlScript.c does what is asked; this has the numbers' names, and puts in what may be left out.
const glNumbers = "DEPTH_BUFFER_BIT=100 STENCIL_BUFFER_BIT=400 COLOR_BUFFER_BIT=4000 POINTS=0 LINES=1 LINE_LOOP=2 LINE_STRIP=3 TRIANGLES=4 TRIANGLE_STRIP=5 TRIANGLE_FAN=6 ZERO=0 ONE=1 SRC_COLOR=300 ONE_MINUS_SRC_COLOR=301 SRC_ALPHA=302 ONE_MINUS_SRC_ALPHA=303 DST_ALPHA=304 ONE_MINUS_DST_ALPHA=305 DST_COLOR=306 ONE_MINUS_DST_COLOR=307 SRC_ALPHA_SATURATE=308 FUNC_ADD=8006 BLEND_EQUATION=8009 BLEND_EQUATION_RGB=8009 BLEND_EQUATION_ALPHA=883d FUNC_SUBTRACT=800a FUNC_REVERSE_SUBTRACT=800b BLEND_DST_RGB=80c8 BLEND_SRC_RGB=80c9 BLEND_DST_ALPHA=80ca BLEND_SRC_ALPHA=80cb CONSTANT_COLOR=8001 ONE_MINUS_CONSTANT_COLOR=8002 CONSTANT_ALPHA=8003 ONE_MINUS_CONSTANT_ALPHA=8004 BLEND_COLOR=8005 ARRAY_BUFFER=8892 ELEMENT_ARRAY_BUFFER=8893 ARRAY_BUFFER_BINDING=8894 ELEMENT_ARRAY_BUFFER_BINDING=8895 STREAM_DRAW=88e0 STATIC_DRAW=88e4 DYNAMIC_DRAW=88e8 BUFFER_SIZE=8764 BUFFER_USAGE=8765 CURRENT_VERTEX_ATTRIB=8626 FRONT=404 BACK=405 FRONT_AND_BACK=408 CULL_FACE=b44 BLEND=be2 DITHER=bd0 STENCIL_TEST=b90 DEPTH_TEST=b71 SCISSOR_TEST=c11 POLYGON_OFFSET_FILL=8037 SAMPLE_ALPHA_TO_COVERAGE=809e SAMPLE_COVERAGE=80a0 NO_ERROR=0 INVALID_ENUM=500 INVALID_VALUE=501 INVALID_OPERATION=502 OUT_OF_MEMORY=505 CW=900 CCW=901 LINE_WIDTH=b21 ALIASED_POINT_SIZE_RANGE=846d ALIASED_LINE_WIDTH_RANGE=846e CULL_FACE_MODE=b45 FRONT_FACE=b46 DEPTH_RANGE=b70 DEPTH_WRITEMASK=b72 DEPTH_CLEAR_VALUE=b73 DEPTH_FUNC=b74 STENCIL_CLEAR_VALUE=b91 STENCIL_FUNC=b92 STENCIL_FAIL=b94 STENCIL_PASS_DEPTH_FAIL=b95 STENCIL_PASS_DEPTH_PASS=b96 STENCIL_REF=b97 STENCIL_VALUE_MASK=b93 STENCIL_WRITEMASK=b98 VIEWPORT=ba2 SCISSOR_BOX=c10 COLOR_CLEAR_VALUE=c22 COLOR_WRITEMASK=c23 UNPACK_ALIGNMENT=cf5 PACK_ALIGNMENT=d05 MAX_TEXTURE_SIZE=d33 MAX_VIEWPORT_DIMS=d3a SUBPIXEL_BITS=d50 RED_BITS=d52 GREEN_BITS=d53 BLUE_BITS=d54 ALPHA_BITS=d55 DEPTH_BITS=d56 STENCIL_BITS=d57 POLYGON_OFFSET_UNITS=2a00 POLYGON_OFFSET_FACTOR=8038 TEXTURE_BINDING_2D=8069 SAMPLE_BUFFERS=80a8 SAMPLES=80a9 COMPRESSED_TEXTURE_FORMATS=86a3 DONT_CARE=1100 FASTEST=1101 NICEST=1102 GENERATE_MIPMAP_HINT=8192 BYTE=1400 UNSIGNED_BYTE=1401 SHORT=1402 UNSIGNED_SHORT=1403 INT=1404 UNSIGNED_INT=1405 FLOAT=1406 DEPTH_COMPONENT=1902 ALPHA=1906 RGB=1907 RGBA=1908 LUMINANCE=1909 LUMINANCE_ALPHA=190a UNSIGNED_SHORT_4_4_4_4=8033 UNSIGNED_SHORT_5_5_5_1=8034 UNSIGNED_SHORT_5_6_5=8363 FRAGMENT_SHADER=8b30 VERTEX_SHADER=8b31 MAX_VERTEX_ATTRIBS=8869 MAX_VERTEX_UNIFORM_VECTORS=8dfb MAX_VARYING_VECTORS=8dfc MAX_COMBINED_TEXTURE_IMAGE_UNITS=8b4d MAX_VERTEX_TEXTURE_IMAGE_UNITS=8b4c MAX_TEXTURE_IMAGE_UNITS=8872 MAX_FRAGMENT_UNIFORM_VECTORS=8dfd SHADER_TYPE=8b4f DELETE_STATUS=8b80 LINK_STATUS=8b82 VALIDATE_STATUS=8b83 ATTACHED_SHADERS=8b85 ACTIVE_UNIFORMS=8b86 ACTIVE_ATTRIBUTES=8b89 SHADING_LANGUAGE_VERSION=8b8c CURRENT_PROGRAM=8b8d NEVER=200 LESS=201 EQUAL=202 LEQUAL=203 GREATER=204 NOTEQUAL=205 GEQUAL=206 ALWAYS=207 KEEP=1e00 REPLACE=1e01 INCR=1e02 DECR=1e03 INVERT=150a INCR_WRAP=8507 DECR_WRAP=8508 VENDOR=1f00 RENDERER=1f01 VERSION=1f02 NEAREST=2600 LINEAR=2601 NEAREST_MIPMAP_NEAREST=2700 LINEAR_MIPMAP_NEAREST=2701 NEAREST_MIPMAP_LINEAR=2702 LINEAR_MIPMAP_LINEAR=2703 TEXTURE_MAG_FILTER=2800 TEXTURE_MIN_FILTER=2801 TEXTURE_WRAP_S=2802 TEXTURE_WRAP_T=2803 TEXTURE_2D=de1 TEXTURE=1702 TEXTURE_CUBE_MAP=8513 TEXTURE_BINDING_CUBE_MAP=8514 TEXTURE_CUBE_MAP_POSITIVE_X=8515 TEXTURE_CUBE_MAP_NEGATIVE_X=8516 TEXTURE_CUBE_MAP_POSITIVE_Y=8517 TEXTURE_CUBE_MAP_NEGATIVE_Y=8518 TEXTURE_CUBE_MAP_POSITIVE_Z=8519 TEXTURE_CUBE_MAP_NEGATIVE_Z=851a MAX_CUBE_MAP_TEXTURE_SIZE=851c ACTIVE_TEXTURE=84e0 REPEAT=2901 CLAMP_TO_EDGE=812f MIRRORED_REPEAT=8370 FLOAT_VEC2=8b50 FLOAT_VEC3=8b51 FLOAT_VEC4=8b52 INT_VEC2=8b53 INT_VEC3=8b54 INT_VEC4=8b55 BOOL=8b56 BOOL_VEC2=8b57 BOOL_VEC3=8b58 BOOL_VEC4=8b59 FLOAT_MAT2=8b5a FLOAT_MAT3=8b5b FLOAT_MAT4=8b5c SAMPLER_2D=8b5e SAMPLER_CUBE=8b60 VERTEX_ATTRIB_ARRAY_ENABLED=8622 VERTEX_ATTRIB_ARRAY_SIZE=8623 VERTEX_ATTRIB_ARRAY_STRIDE=8624 VERTEX_ATTRIB_ARRAY_TYPE=8625 VERTEX_ATTRIB_ARRAY_NORMALIZED=886a VERTEX_ATTRIB_ARRAY_POINTER=8645 VERTEX_ATTRIB_ARRAY_BUFFER_BINDING=889f IMPLEMENTATION_COLOR_READ_TYPE=8b9a IMPLEMENTATION_COLOR_READ_FORMAT=8b9b COMPILE_STATUS=8b81 LOW_FLOAT=8df0 MEDIUM_FLOAT=8df1 HIGH_FLOAT=8df2 LOW_INT=8df3 MEDIUM_INT=8df4 HIGH_INT=8df5 FRAMEBUFFER=8d40 RENDERBUFFER=8d41 RGBA4=8056 RGB5_A1=8057 RGBA8=8058 RGB565=8d62 DEPTH_COMPONENT16=81a5 STENCIL_INDEX8=8d48 DEPTH_STENCIL=84f9 RENDERBUFFER_WIDTH=8d42 RENDERBUFFER_HEIGHT=8d43 FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE=8cd0 FRAMEBUFFER_ATTACHMENT_OBJECT_NAME=8cd1 COLOR_ATTACHMENT0=8ce0 DEPTH_ATTACHMENT=8d00 STENCIL_ATTACHMENT=8d20 DEPTH_STENCIL_ATTACHMENT=821a NONE=0 FRAMEBUFFER_COMPLETE=8cd5 FRAMEBUFFER_INCOMPLETE_ATTACHMENT=8cd6 FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT=8cd7 FRAMEBUFFER_INCOMPLETE_DIMENSIONS=8cd9 FRAMEBUFFER_UNSUPPORTED=8cdd FRAMEBUFFER_BINDING=8ca6 RENDERBUFFER_BINDING=8ca7 MAX_RENDERBUFFER_SIZE=84e8 INVALID_FRAMEBUFFER_OPERATION=506 UNPACK_FLIP_Y_WEBGL=9240 UNPACK_PREMULTIPLY_ALPHA_WEBGL=9241 CONTEXT_LOST_WEBGL=9242 UNPACK_COLORSPACE_CONVERSION_WEBGL=9243 BROWSER_DEFAULT_WEBGL=9244 STENCIL_BACK_FUNC=8800 STENCIL_BACK_FAIL=8801 STENCIL_BACK_PASS_DEPTH_FAIL=8802 STENCIL_BACK_PASS_DEPTH_PASS=8803 STENCIL_BACK_REF=8ca3 STENCIL_BACK_VALUE_MASK=8ca4 STENCIL_BACK_WRITEMASK=8ca5 SAMPLE_COVERAGE_VALUE=80aa SAMPLE_COVERAGE_INVERT=80ab RENDERBUFFER_INTERNAL_FORMAT=8d44 RENDERBUFFER_RED_SIZE=8d50 RENDERBUFFER_GREEN_SIZE=8d51 RENDERBUFFER_BLUE_SIZE=8d52 RENDERBUFFER_ALPHA_SIZE=8d53 RENDERBUFFER_DEPTH_SIZE=8d54 RENDERBUFFER_STENCIL_SIZE=8d55 FRAMEBUFFER_ATTACHMENT_TEXTURE_LEVEL=8cd2 FRAMEBUFFER_ATTACHMENT_TEXTURE_CUBE_MAP_FACE=8cd3";
const glMoreNumbers = "READ_BUFFER=c02 UNPACK_ROW_LENGTH=cf2 UNPACK_SKIP_ROWS=cf3 UNPACK_SKIP_PIXELS=cf4 PACK_ROW_LENGTH=d02 PACK_SKIP_ROWS=d03 PACK_SKIP_PIXELS=d04 COLOR=1800 DEPTH=1801 STENCIL=1802 RED=1903 RGB8=8051 RGB10_A2=8059 TEXTURE_BINDING_3D=806a UNPACK_SKIP_IMAGES=806d UNPACK_IMAGE_HEIGHT=806e TEXTURE_3D=806f TEXTURE_WRAP_R=8072 MAX_3D_TEXTURE_SIZE=8073 UNSIGNED_INT_2_10_10_10_REV=8368 MAX_ELEMENTS_VERTICES=80e8 MAX_ELEMENTS_INDICES=80e9 TEXTURE_MIN_LOD=813a TEXTURE_MAX_LOD=813b TEXTURE_BASE_LEVEL=813c TEXTURE_MAX_LEVEL=813d MIN=8007 MAX=8008 DEPTH_COMPONENT24=81a6 MAX_TEXTURE_LOD_BIAS=84fd TEXTURE_COMPARE_MODE=884c TEXTURE_COMPARE_FUNC=884d CURRENT_QUERY=8865 QUERY_RESULT=8866 QUERY_RESULT_AVAILABLE=8867 STREAM_READ=88e1 STREAM_COPY=88e2 STATIC_READ=88e5 STATIC_COPY=88e6 DYNAMIC_READ=88e9 DYNAMIC_COPY=88ea MAX_DRAW_BUFFERS=8824 MAX_FRAGMENT_UNIFORM_COMPONENTS=8b49 MAX_VERTEX_UNIFORM_COMPONENTS=8b4a SAMPLER_3D=8b5f SAMPLER_2D_SHADOW=8b62 PIXEL_PACK_BUFFER=88eb PIXEL_UNPACK_BUFFER=88ec PIXEL_PACK_BUFFER_BINDING=88ed PIXEL_UNPACK_BUFFER_BINDING=88ef FLOAT_MAT2x3=8b65 FLOAT_MAT2x4=8b66 FLOAT_MAT3x2=8b67 FLOAT_MAT3x4=8b68 FLOAT_MAT4x2=8b69 FLOAT_MAT4x3=8b6a SRGB=8c40 SRGB8=8c41 SRGB8_ALPHA8=8c43 COMPARE_REF_TO_TEXTURE=884e RGBA32F=8814 RGB32F=8815 RGBA16F=881a RGB16F=881b VERTEX_ATTRIB_ARRAY_INTEGER=88fd MAX_ARRAY_TEXTURE_LAYERS=88ff MIN_PROGRAM_TEXEL_OFFSET=8904 MAX_PROGRAM_TEXEL_OFFSET=8905 MAX_VARYING_COMPONENTS=8b4b TEXTURE_2D_ARRAY=8c1a TEXTURE_BINDING_2D_ARRAY=8c1d R11F_G11F_B10F=8c3a UNSIGNED_INT_10F_11F_11F_REV=8c3b RGB9_E5=8c3d UNSIGNED_INT_5_9_9_9_REV=8c3e TRANSFORM_FEEDBACK_VARYINGS=8c83 RASTERIZER_DISCARD=8c89 INTERLEAVED_ATTRIBS=8c8c SEPARATE_ATTRIBS=8c8d TRANSFORM_FEEDBACK_BUFFER=8c8e RGBA32UI=8d70 RGB32UI=8d71 RGBA16UI=8d76 RGB16UI=8d77 RGBA8UI=8d7c RGB8UI=8d7d RGBA32I=8d82 RGB32I=8d83 RGBA16I=8d88 RGB16I=8d89 RGBA8I=8d8e RGB8I=8d8f RED_INTEGER=8d94 RGB_INTEGER=8d98 RGBA_INTEGER=8d99 SAMPLER_2D_ARRAY=8dc1 SAMPLER_2D_ARRAY_SHADOW=8dc4 SAMPLER_CUBE_SHADOW=8dc5 UNSIGNED_INT_VEC2=8dc6 UNSIGNED_INT_VEC3=8dc7 UNSIGNED_INT_VEC4=8dc8 INT_SAMPLER_2D=8dca INT_SAMPLER_3D=8dcb INT_SAMPLER_CUBE=8dcc INT_SAMPLER_2D_ARRAY=8dcf UNSIGNED_INT_SAMPLER_2D=8dd2 UNSIGNED_INT_SAMPLER_3D=8dd3 UNSIGNED_INT_SAMPLER_CUBE=8dd4 UNSIGNED_INT_SAMPLER_2D_ARRAY=8dd7 DEPTH_COMPONENT32F=8cac DEPTH32F_STENCIL8=8cad FLOAT_32_UNSIGNED_INT_24_8_REV=8dad FRAMEBUFFER_DEFAULT=8218 UNSIGNED_INT_24_8=84fa DEPTH24_STENCIL8=88f0 UNSIGNED_NORMALIZED=8c17 DRAW_FRAMEBUFFER_BINDING=8ca6 READ_FRAMEBUFFER=8ca8 DRAW_FRAMEBUFFER=8ca9 READ_FRAMEBUFFER_BINDING=8caa RENDERBUFFER_SAMPLES=8cab MAX_COLOR_ATTACHMENTS=8cdf FRAMEBUFFER_INCOMPLETE_MULTISAMPLE=8d56 MAX_SAMPLES=8d57 HALF_FLOAT=140b RG=8227 RG_INTEGER=8228 R8=8229 RG8=822b R16F=822d R32F=822e RG16F=822f RG32F=8230 R8I=8231 R8UI=8232 R16I=8233 R16UI=8234 R32I=8235 R32UI=8236 RG8I=8237 RG8UI=8238 RG16I=8239 RG16UI=823a RG32I=823b RG32UI=823c VERTEX_ARRAY_BINDING=85b5 R8_SNORM=8f94 RG8_SNORM=8f95 RGB8_SNORM=8f96 RGBA8_SNORM=8f97 SIGNED_NORMALIZED=8f9c COPY_READ_BUFFER=8f36 COPY_WRITE_BUFFER=8f37 UNIFORM_BUFFER=8a11 UNIFORM_BUFFER_BINDING=8a28 MAX_VERTEX_UNIFORM_BLOCKS=8a2b MAX_FRAGMENT_UNIFORM_BLOCKS=8a2d MAX_COMBINED_UNIFORM_BLOCKS=8a2e MAX_UNIFORM_BUFFER_BINDINGS=8a2f MAX_UNIFORM_BLOCK_SIZE=8a30 UNIFORM_BUFFER_OFFSET_ALIGNMENT=8a34 ACTIVE_UNIFORM_BLOCKS=8a36 UNIFORM_TYPE=8a37 UNIFORM_SIZE=8a38 UNIFORM_BLOCK_INDEX=8a3a UNIFORM_OFFSET=8a3b UNIFORM_ARRAY_STRIDE=8a3c UNIFORM_MATRIX_STRIDE=8a3d UNIFORM_IS_ROW_MAJOR=8a3e UNIFORM_BLOCK_BINDING=8a3f UNIFORM_BLOCK_DATA_SIZE=8a40 UNIFORM_BLOCK_ACTIVE_UNIFORMS=8a42 UNIFORM_BLOCK_ACTIVE_UNIFORM_INDICES=8a43 UNIFORM_BLOCK_REFERENCED_BY_VERTEX_SHADER=8a44 UNIFORM_BLOCK_REFERENCED_BY_FRAGMENT_SHADER=8a46 INVALID_INDEX=ffffffff MAX_VERTEX_OUTPUT_COMPONENTS=9122 MAX_FRAGMENT_INPUT_COMPONENTS=9125 MAX_SERVER_WAIT_TIMEOUT=9111 OBJECT_TYPE=9112 SYNC_CONDITION=9113 SYNC_STATUS=9114 SYNC_FLAGS=9115 SYNC_FENCE=9116 SYNC_GPU_COMMANDS_COMPLETE=9117 UNSIGNALED=9118 SIGNALED=9119 ALREADY_SIGNALED=911a TIMEOUT_EXPIRED=911b CONDITION_SATISFIED=911c WAIT_FAILED=911d SYNC_FLUSH_COMMANDS_BIT=1 VERTEX_ATTRIB_ARRAY_DIVISOR=88fe ANY_SAMPLES_PASSED=8c2f ANY_SAMPLES_PASSED_CONSERVATIVE=8d6a SAMPLER_BINDING=8919 RGB10_A2UI=906f INT_2_10_10_10_REV=8d9f TRANSFORM_FEEDBACK=8e22 TRANSFORM_FEEDBACK_BINDING=8e25 TEXTURE_IMMUTABLE_FORMAT=912f MAX_ELEMENT_INDEX=8d6b TEXTURE_IMMUTABLE_LEVELS=82df TIMEOUT_IGNORED=-1 MAX_CLIENT_WAIT_TIMEOUT_WEBGL=9247 FRAGMENT_SHADER_DERIVATIVE_HINT=8b8b FRAMEBUFFER_ATTACHMENT_COLOR_ENCODING=8210 FRAMEBUFFER_ATTACHMENT_COMPONENT_TYPE=8211 FRAMEBUFFER_ATTACHMENT_RED_SIZE=8212 FRAMEBUFFER_ATTACHMENT_GREEN_SIZE=8213 FRAMEBUFFER_ATTACHMENT_BLUE_SIZE=8214 FRAMEBUFFER_ATTACHMENT_ALPHA_SIZE=8215 FRAMEBUFFER_ATTACHMENT_DEPTH_SIZE=8216 FRAMEBUFFER_ATTACHMENT_STENCIL_SIZE=8217 FRAMEBUFFER_ATTACHMENT_TEXTURE_LAYER=8cd4 COPY_READ_BUFFER_BINDING=8f36 COPY_WRITE_BUFFER_BINDING=8f37 UNIFORM_BUFFER_START=8a29 UNIFORM_BUFFER_SIZE=8a2a MAX_COMBINED_VERTEX_UNIFORM_COMPONENTS=8a31 MAX_COMBINED_FRAGMENT_UNIFORM_COMPONENTS=8a33 TRANSFORM_FEEDBACK_BUFFER_MODE=8c7f MAX_TRANSFORM_FEEDBACK_SEPARATE_COMPONENTS=8c80 TRANSFORM_FEEDBACK_BUFFER_START=8c84 TRANSFORM_FEEDBACK_BUFFER_SIZE=8c85 TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN=8c88 MAX_TRANSFORM_FEEDBACK_INTERLEAVED_COMPONENTS=8c8a MAX_TRANSFORM_FEEDBACK_SEPARATE_ATTRIBS=8c8b TRANSFORM_FEEDBACK_BUFFER_BINDING=8c8f TRANSFORM_FEEDBACK_PAUSED=8e23 TRANSFORM_FEEDBACK_ACTIVE=8e24";
const glClass = name => ({ [name]: class { constructor(key) { throw new TypeError("Illegal constructor"); } } })[name];
const glThings = ["", "WebGLBuffer", "WebGLTexture", "WebGLRenderbuffer", "WebGLFramebuffer", "WebGLShader", "WebGLProgram", "WebGLVertexArrayObject", "WebGLSampler", "WebGLQuery", "WebGLSync", "WebGLUniformLocation", "WebGLTransformFeedback"].map(name => { const kind = glClass(name || "WebGLObject"); expose({ [kind.name]: kind }); return kind.prototype; });
native.setGlKinds(glThings);
const WebGLRenderingContext = glClass("WebGLRenderingContext"), WebGL2RenderingContext = glClass("WebGL2RenderingContext");
expose({ WebGLRenderingContext, WebGL2RenderingContext, WebGLActiveInfo: glClass("WebGLActiveInfo"), WebGLShaderPrecisionFormat: glClass("WebGLShaderPrecisionFormat"), WebGLContextEvent: named("WebGLContextEvent", eventKind(Event, { statusMessage: "" })) });
const glPicture = from => from instanceof ImageData ? from.data : from instanceof ImageBitmap ? from[hidden] : from, sizeOfGlPicture = from => from instanceof ImageData ? [from.width, from.height] : [-1, -1];      // of others it is known what is in them
// Bytes, or how many there are in the buffer and where: the number for a buffer always comes first.
const packedFrom = (gl, from) => { if (ArrayBuffer.isView(from[0])) return [0, ...from]; if (gl[hidden].kind === "webgl2" && typeof from[0] === "number") return [from[0], Number(from[1] ?? 0)]; throw new TypeError("The texture is not an ArrayBufferView"); };
const glMembers = {
    texImage2D(target, level, inside, ...n) { if (n.length <= 3) this.texImage(target, level, inside, ...sizeOfGlPicture(n[2]), 1, n[0], n[1], glPicture(n[2])); else this.texImage(target, level, inside, n[0], n[1], 1, n[3], n[4], glPicture(n[5]), ...n.slice(6)); },
    texImage3D(target, level, inside, width, height, depth, border, format, type, from, ...n) { this.texImage(target, level, inside, width, height, depth, format, type, glPicture(from), ...n); },
    texSubImage2D(target, level, x, y, ...n) { if (n.length <= 3) this.texSubImage(target, level, x, y, 0, ...sizeOfGlPicture(n[2]), 1, n[0], n[1], glPicture(n[2])); else this.texSubImage(target, level, x, y, 0, n[0], n[1], 1, n[2], n[3], glPicture(n[4]), ...n.slice(5)); },
    texSubImage3D(target, level, x, y, z, width, height, depth, format, type, from, ...n) { this.texSubImage(target, level, x, y, z, width, height, depth, format, type, glPicture(from), ...n); },
    getContextAttributes() { return { ...this[hidden].options }; }, isContextLost() { return false; }, flush() {}, finish() {}, hint() {}, sampleCoverage() {}, invalidateSubFramebuffer() {}, makeXRCompatible() { return Promise.resolve(); },
    clientWaitSync() { return 0x911A; }, waitSync() {}, getSyncParameter(sync, what) { return { 0x9112: 0x9116, 0x9113: 0x9117, 0x9114: 0x9119, 0x9115: 0 }[what] ?? null; },
    compressedTexImage2D(target, level, inside, width, height, border, ...n) { this.packedImage(target, level, inside, width, height, 1, border, ...packedFrom(this, n)); }, compressedTexImage3D(target, level, inside, width, height, depth, border, ...n) { this.packedImage(target, level, inside, width, height, depth, border, ...packedFrom(this, n)); },
    compressedTexSubImage2D(target, level, x, y, width, height, format, ...n) { this.packedPart(target, level, x, y, 0, width, height, 1, format, ...packedFrom(this, n)); }, compressedTexSubImage3D(target, level, x, y, z, width, height, depth, format, ...n) { this.packedPart(target, level, x, y, z, width, height, depth, format, ...packedFrom(this, n)); },
    getUniformIndices(program, names) { const count = this.getProgramParameter(program, 0x8B86), all = Array.from({ length: count }, (one, index) => this.getActiveUniform(program, index).name.replace(/\[0\]$/, "")); return names.map(name => { const place = all.indexOf(name.replace(/\[0\]$/, "")); return place < 0 ? 0xFFFFFFFF : place; }); },
    getShaderPrecisionFormat(shader, kind) { return kind >= 0x8DF3 ? { rangeMin: 31, rangeMax: 30, precision: 0 } : { rangeMin: 127, rangeMax: 127, precision: 23 }; },
    getSupportedExtensions() { return Object.keys(glExtensions[this[hidden].kind]); }, getExtension(name) { const own = this[hidden], known = glExtensions[own.kind], found = Object.keys(known).find(one => small(one) === small(name)); return found ? own.extensions[found] ??= known[found](this) : null; },
    get drawingBufferWidth() { return this.canvas.width; }, get drawingBufferHeight() { return this.canvas.height; }, drawingBufferColorSpace: "srgb", unpackColorSpace: "srgb"
};
// What WebGL 1 has as an extension WebGL 2 has by itself, under names without their endings.
const lent = (gl, ending, names, numbers = {}) => { const made = { ...numbers }; for (const name of names.split(" ")) made[name + ending] = (...values) => gl[name](...values); return made; };
const nothingMore = () => ({});
const packedTextures = {
    WEBGL_compressed_texture_s3tc: gl => { gl.allowPacked(1); return { COMPRESSED_RGB_S3TC_DXT1_EXT: 0x83F0, COMPRESSED_RGBA_S3TC_DXT1_EXT: 0x83F1, COMPRESSED_RGBA_S3TC_DXT3_EXT: 0x83F2, COMPRESSED_RGBA_S3TC_DXT5_EXT: 0x83F3 }; },
    WEBGL_compressed_texture_s3tc_srgb: gl => { gl.allowPacked(2); return { COMPRESSED_SRGB_S3TC_DXT1_EXT: 0x8C4C, COMPRESSED_SRGB_ALPHA_S3TC_DXT1_EXT: 0x8C4D, COMPRESSED_SRGB_ALPHA_S3TC_DXT3_EXT: 0x8C4E, COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT: 0x8C4F }; },
    EXT_texture_compression_rgtc: gl => { gl.allowPacked(4); return { COMPRESSED_RED_RGTC1_EXT: 0x8DBB, COMPRESSED_SIGNED_RED_RGTC1_EXT: 0x8DBC, COMPRESSED_RED_GREEN_RGTC2_EXT: 0x8DBD, COMPRESSED_SIGNED_RED_GREEN_RGTC2_EXT: 0x8DBE }; }
};
const clipControl = gl => ({ LOWER_LEFT_EXT: 0x8CA1, UPPER_LEFT_EXT: 0x8CA2, NEGATIVE_ONE_TO_ONE_EXT: 0x935E, ZERO_TO_ONE_EXT: 0x935F, CLIP_ORIGIN_EXT: 0x935C, CLIP_DEPTH_MODE_EXT: 0x935D, clipControlEXT(origin, depth) { gl.controlClip(origin, depth); } });
const glExtensions = {
    webgl2: { ...packedTextures, EXT_clip_control: clipControl, EXT_color_buffer_float: nothingMore, EXT_color_buffer_half_float: nothingMore, OES_texture_float_linear: nothingMore, EXT_float_blend: nothingMore, WEBGL_debug_renderer_info: () => ({ UNMASKED_VENDOR_WEBGL: 0x9245, UNMASKED_RENDERER_WEBGL: 0x9246 }), WEBGL_lose_context: () => ({ loseContext() {}, restoreContext() {} }) },
    webgl: { ...packedTextures, EXT_clip_control: clipControl,
        ANGLE_instanced_arrays: gl => lent(gl, "ANGLE", "drawArraysInstanced drawElementsInstanced vertexAttribDivisor", { VERTEX_ATTRIB_ARRAY_DIVISOR_ANGLE: 0x88FE }), OES_vertex_array_object: gl => lent(gl, "OES", "createVertexArray deleteVertexArray isVertexArray bindVertexArray", { VERTEX_ARRAY_BINDING_OES: 0x85B5 }),
        WEBGL_draw_buffers: gl => { const made = lent(gl, "WEBGL", "drawBuffers", { MAX_COLOR_ATTACHMENTS_WEBGL: 0x8CDF, MAX_DRAW_BUFFERS_WEBGL: 0x8824 }); for (let index = 0; index < 8; index++) made["COLOR_ATTACHMENT" + index + "_WEBGL"] = 0x8CE0 + index; return made; },
        OES_element_index_uint: nothingMore, OES_standard_derivatives: () => ({ FRAGMENT_SHADER_DERIVATIVE_HINT_OES: 0x8B8B }), OES_texture_float: nothingMore, OES_texture_float_linear: nothingMore, OES_texture_half_float: () => ({ HALF_FLOAT_OES: 0x8D61 }), OES_texture_half_float_linear: nothingMore, WEBGL_color_buffer_float: () => ({ RGBA32F_EXT: 0x8814 }), EXT_color_buffer_half_float: () => ({ RGBA16F_EXT: 0x881A }), EXT_float_blend: nothingMore,
        WEBGL_depth_texture: () => ({ UNSIGNED_INT_24_8_WEBGL: 0x84FA }), EXT_blend_minmax: () => ({ MIN_EXT: 0x8007, MAX_EXT: 0x8008 }), EXT_frag_depth: nothingMore, EXT_shader_texture_lod: nothingMore, EXT_sRGB: () => ({ SRGB_EXT: 0x8C40, SRGB_ALPHA_EXT: 0x8C42, SRGB8_ALPHA8_EXT: 0x8C43 }), WEBGL_debug_renderer_info: () => ({ UNMASKED_VENDOR_WEBGL: 0x9245, UNMASKED_RENDERER_WEBGL: 0x9246 }), WEBGL_lose_context: () => ({ loseContext() {}, restoreContext() {} })
    }
};
let hasGlMembers = false;
const giveGlMembers = () => { // pages that do not draw with it do not pay for it
    hasGlMembers = true;
    for (const kind of [WebGLRenderingContext, WebGL2RenderingContext]) {
        const all = { ...glNamed(glNumbers) }; if (kind === WebGL2RenderingContext) Object.assign(all, glNamed(glMoreNumbers));
        for (let index = 0; index < 32; index++) { all["TEXTURE" + index] = 0x84C0 + index; if (index < 16 && kind === WebGL2RenderingContext) { all["COLOR_ATTACHMENT" + index] = 0x8CE0 + index; all["DRAW_BUFFER" + index] = 0x8825 + index; } }
        for (const name in all) { define(kind, name, { value: all[name], enumerable: true }); define(kind.prototype, name, { value: all[name], enumerable: true }); }
        copy(kind.prototype, native.gl); copy(kind.prototype, glMembers);
    }
    for (const name of "createVertexArray deleteVertexArray isVertexArray bindVertexArray drawArraysInstanced drawElementsInstanced vertexAttribDivisor drawBuffers".split(" ")) { const own = native.gl[name]; define(WebGLRenderingContext.prototype, name, { value: own, enumerable: false }); }
};
const glNamed = text => Object.fromEntries(text.split(" ").map(one => { const [name, number] = one.split("="); return [name, number === "-1" ? -1 : parseInt(number, 16)]; }));
for (const kind of [WebGLRenderingContext, WebGL2RenderingContext]) for (const [name, number] of [["FRAGMENT_SHADER", 0x8B30], ["VERTEX_SHADER", 0x8B31], ["MAX_TEXTURE_SIZE", 0xD33]]) define(kind, name, { value: number, configurable: true, enumerable: true });
const makeGlContext = (canvas, kind, wanted) => {
    if (!hasGlMembers) giveGlMembers();
    const options = { alpha: true, depth: true, stencil: false, antialias: true, premultipliedAlpha: true, preserveDrawingBuffer: false, powerPreference: "default", failIfMajorPerformanceCaveat: false, desynchronized: false, xrCompatible: false };
    for (const name in options) if (wanted[name] !== undefined) options[name] = typeof options[name] === "boolean" ? !!wanted[name] : wanted[name];
    const made = options.failIfMajorPerformanceCaveat ? null : native.makeGl(canvas, (kind === "webgl2" ? WebGL2RenderingContext : WebGLRenderingContext).prototype, kind === "webgl2", options.alpha, options.depth, options.stencil, options.antialias, options.premultipliedAlpha, options.preserveDrawingBuffer);
    if (!made) { fire(canvas, new WebGLContextEvent("webglcontextcreationerror", { statusMessage: "There is no room for it" })); return null; }
    define(made, "canvas", { value: canvas, enumerable: true }); define(made, hidden, { value: { kind, options, extensions: {} } });
    return made;
};
const { WebGLContextEvent } = window;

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
        const own = { list: [], waiting: [], isClosed: false, problem: null, locked: false, isUsed: false, isPulling: false, isStarted: false, source, reader: null };
        define(this, hidden, { value: own });
        own.settle = () => { if (own.reader && (own.problem || own.isClosed && !own.list.length)) { if (own.problem) own.reader.no(own.problem.problem); else own.reader.yes(); } };
        own.pull = () => {
            if (!own.isStarted || own.isPulling || own.isClosed || own.problem || !own.waiting.length || !source.pull) return;
            own.isPulling = true;
            Promise.resolve().then(() => { if (!own.isClosed && !own.problem) return source.pull(own.controller); }).then(() => { own.isPulling = false; own.pull(); }, own.controller.error);
        };
        own.controller = {
            get desiredSize() { return own.problem ? null : own.isClosed ? 0 : 1 - own.list.length; },
            enqueue: value => { if (own.isClosed || own.problem) throw new TypeError("The stream has ended"); const next = own.waiting.shift(); if (next) next.yes({ value, done: false }); else own.list.push(value); },
            close: () => { if (own.isClosed || own.problem) return; own.isClosed = true; for (const next of own.waiting.splice(0)) next.yes({ value: undefined, done: true }); own.settle(); },
            error: problem => { if (own.problem || own.isClosed && !own.list.length) return; own.problem = { problem }; own.list = []; for (const next of own.waiting.splice(0)) next.no(problem); own.settle(); }
        };
        own.cancel = reason => {
            own.isUsed = true;
            if (own.problem) return Promise.reject(own.problem.problem);
            const wasClosed = own.isClosed; own.list = []; own.controller.close(); own.settle();
            if (wasClosed) return Promise.resolve();
            return Promise.resolve().then(() => source.cancel?.(reason));
        };
        try { Promise.resolve(source.start?.(own.controller)).then(() => { own.isStarted = true; own.pull(); }, own.controller.error); }
        catch (problem) { own.controller.error(problem); }
    }
    get locked() { return this[hidden].locked; }
    getReader() {
        const own = this[hidden]; if (own.locked) throw new TypeError("The stream is locked"); own.locked = true;
        const reader = {}; reader.closed = new Promise((yes, no) => { reader.yes = yes; reader.no = no; }); reader.closed.catch(() => {}); own.reader = reader; own.settle();
        const read = () => {
            if (own.reader !== reader) return Promise.reject(new TypeError("The reader was released"));
            own.isUsed = true;
            if (own.problem) return Promise.reject(own.problem.problem);
            if (own.list.length) { const value = own.list.shift(); own.settle(); return Promise.resolve({ value, done: false }); }
            if (own.isClosed) return Promise.resolve({ value: undefined, done: true });
            return new Promise((yes, no) => { own.waiting.push({ yes, no }); own.pull(); });
        };
        return { read, closed: reader.closed, releaseLock() { if (own.reader !== reader) return; const problem = new TypeError("The reader was released"); for (const next of own.waiting.splice(0)) next.no(problem); reader.no(problem); own.reader = null; own.locked = false; }, cancel: reason => own.reader !== reader ? Promise.reject(new TypeError("The reader was released")) : own.cancel(reason) };
    }
    cancel(reason) { const own = this[hidden]; return own.locked ? Promise.reject(new TypeError("The stream is locked")) : own.cancel(reason); }
    async *[Symbol.asyncIterator]() { const reader = this.getReader(); let ended = false; try { for (;;) { const { value, done } = await reader.read(); if (done) { ended = true; return; } yield value; } } finally { try { if (!ended) await reader.cancel(); } finally { reader.releaseLock(); } } }
    tee() {
        const reader = this.getReader(), controllers = [], cancelled = [false, false], reasons = [];
        let reading = null, ended = false, finishCancel;
        const cancellation = new Promise(resolve => { finishCancel = resolve; });
        const part = index => new ReadableStream({
            start(controller) { controllers[index] = controller; },
            pull() {
                if (ended) return;
                if (!reading) reading = reader.read().then(({ value, done }) => {
                    if (done) { ended = true; reader.releaseLock(); finishCancel(); }
                    for (let place = 0; place < 2; place++) if (!cancelled[place]) { if (done) controllers[place].close(); else controllers[place].enqueue(value instanceof Uint8Array ? value.slice() : value); }
                }, problem => { ended = true; for (let place = 0; place < 2; place++) if (!cancelled[place]) controllers[place].error(problem); reader.releaseLock(); finishCancel(); }).finally(() => { reading = null; });
                return reading;
            },
            cancel(reason) { cancelled[index] = true; reasons[index] = reason; if (cancelled[0] && cancelled[1] && !ended) { ended = true; return reader.cancel(reasons).finally(() => { reader.releaseLock(); finishCancel(); }); } return cancellation; }
        });
        return [part(0), part(1)];
    }
}
expose({ DOMPoint, DOMPointReadOnly: DOMPoint, DOMMatrix, DOMMatrixReadOnly: DOMMatrix, WebKitCSSMatrix: DOMMatrix, WebSocket, EventSource, ReadableStream, reportError: report, captureEvents() {}, releaseEvents() {}, crossOriginIsolated: false, locationbar: { visible: true }, menubar: { visible: true }, toolbar: { visible: true }, statusbar: { visible: true }, personalbar: { visible: true }, moveBy() {}, resizeBy() {} });

// MARK: WebAssembly, and workers

if (native.wasm) {
    const wasm = native.wasm, shown = new Map(), Raw = Symbol("raw");     // shown: what scripts have for what is in Wasm.c
    class CompileError extends Error { get name() { return "CompileError"; } } class LinkError extends Error { get name() { return "LinkError"; } } class RuntimeError extends Error { get name() { return "RuntimeError"; } }
    const errors = { CompileError, LinkError, RuntimeError, RangeError };
    wasm.setErrors((kind, text) => new errors[kind](text));
    const limits = from => { if (typeof from !== "object" || from === null || from.initial === undefined && from.minimum === undefined) throw new TypeError("It has to say how large it is"); const least = Number(from.initial ?? from.minimum), most = from.maximum === undefined ? undefined : Number(from.maximum); if (!(least >= 0 && least <= 4294967295) || most !== undefined && !(most >= 0 && most <= 4294967295)) throw new TypeError("A size is wrong"); if (most < least) throw new RangeError("It is larger than it may become"); return [least, most]; };
    const keep = (one, raw) => { define(one, hidden, { value: raw }); shown.set(raw, one); return one; };
    class Memory { constructor(from) { if (from?.[Raw]) return keep(this, from[Raw]); const [least, most] = limits(from); if (from.shared) throw new TypeError("Shared memory is not known here"); if (least > 65536 || most > 65536) throw new RangeError("A memory has 65536 pages at most"); keep(this, wasm.memory(least, most)); } get buffer() { return wasm.buffer(this[hidden]); } grow(more) { return wasm.grow(this[hidden], more); } }
    class Table { constructor(from, value) { if (from?.[Raw]) return keep(this, from[Raw]); const [least, most] = limits(from); if (!/^(anyfunc|funcref)$/.test(from.element)) throw new TypeError("A table of that is not known here"); keep(this, wasm.table(least, most, value)); } get length() { return wasm.tableLength(this[hidden]); } get(index) { return wasm.tableGet(this[hidden], index); } set(index, value) { wasm.tableSet(this[hidden], index, value); } grow(more, value) { return wasm.grow(this[hidden], more, value); } }
    class Global { constructor(from, value) { if (from?.[Raw]) return keep(this, from[Raw]); keep(this, wasm.global(String(from?.value), !!from?.mutable, value === undefined && from?.value === "i64" ? 0n : value)); } get value() { return wasm.globalGet(this[hidden]); } set value(value) { wasm.globalSet(this[hidden], value); } valueOf() { return this.value; } }
    const kinds = { memory: Memory, table: Table, global: Global };
    class Module {
        constructor(bytes) { define(this, hidden, { value: wasm.compile(bytes) }); }
        static imports(module) { return module[hidden][1].map(([from, name, kind]) => ({ module: from, name, kind })); } static exports(module) { return module[hidden][2].map(([name, kind]) => ({ name, kind })); } static customSections() { return []; }
    }
    class Instance {
        constructor(module, from) {
            if (!(module instanceof Module)) throw new TypeError("That is not a module");
            const [raw, imports, exports] = module[hidden], given = {};
            if (imports.length && (typeof from !== "object" || from === null)) throw new TypeError("It wants things from outside");
            const values = imports.map(([place, name]) => { const part = from[place]; if (part === null || typeof part !== "object" && typeof part !== "function") throw new TypeError("There is no " + place + " in what it is given"); const value = part[name]; return value?.[hidden] ?? value; });
            const made = wasm.instantiate(raw, values);
            exports.forEach(([name, kind], index) => define(given, name, { value: kinds[kind] ? shown.get(made[index]) ?? new kinds[kind]({ [Raw]: made[index] }) : made[index], enumerable: true }));
            define(this, "exports", { value: Object.freeze(Object.setPrototypeOf(given, null)), enumerable: true });
        }
    }
    const later = make => new Promise((yes, no) => { queueMicrotask(() => { try { yes(make()); } catch (problem) { no(problem); } }); }), fetched = async from => { const answer = await from; if (!(answer instanceof Response) || !answer.ok) throw new TypeError("WebAssembly did not come"); return answer.arrayBuffer(); };
    const instantiate = (from, given) => later(() => { if (from instanceof Module) return new Instance(from, given); const module = new Module(from); return { module, instance: new Instance(module, given) }; });
    const WebAssembly = { Module, Instance, Memory, Table, Global, CompileError, LinkError, RuntimeError, compile: bytes => later(() => new Module(bytes)), instantiate, validate(bytes) { if (!(ArrayBuffer.isView(bytes) || kindOf(bytes) === "ArrayBuffer")) throw new TypeError("WebAssembly wants bytes"); try { new Module(bytes); return true; } catch { return false; } }, compileStreaming: async from => new Module(await fetched(from)), instantiateStreaming: async (from, given) => instantiate(await fetched(from), given) };
    for (const name of ["Module", "Instance", "Memory", "Table", "Global"]) tag(WebAssembly[name].prototype, "WebAssembly." + name);
    tag(WebAssembly, "WebAssembly"); give(window, { WebAssembly });
}
const WebAssembly = window.WebAssembly ?? { Module: class Module {} };       // some computers have none

// Three.js has textures decoded by a worker (KTX2Loader), which takes long and gives the same for the same every time. So what
// it gives is kept on this computer, under a name made of all it depends on; and the worker begins only when something is new.
const isDecoder = text => text.includes("KTX2File") && text.includes("transcodeImage") && text.includes("initializeBasis");
const pack = data => {
    const parts = [], known = JSON.stringify(data, (key, value) => { if (!ArrayBuffer.isView(value)) return value; const bytes = new Uint8Array(value.buffer, value.byteOffset, value.byteLength); parts.push(bytes); return { packed: value.constructor.name, length: bytes.length }; });
    const head = new TextEncoder().encode(known), all = new Uint8Array(parts.reduce((sum, one) => sum + one.length, 4 + head.length));
    new DataView(all.buffer).setUint32(0, head.length); all.set(head, 4);
    let place = 4 + head.length; for (const one of parts) { all.set(one, place); place += one.length; }
    return all;
};
const unpack = all => {
    const length = new DataView(all.buffer, all.byteOffset).getUint32(0); let place = 4 + length;
    return JSON.parse(new TextDecoder().decode(all.subarray(4, place)), (key, value) => { if (!value?.packed) return value; const bytes = all.slice(place, place += value.length); return value.packed === "Uint16Array" ? new Uint16Array(bytes.buffer) : bytes; });
};

// A worker has a world of its own in this same program: its turn comes when nobody else has one.
class Worker extends EventTarget {
    constructor(address, options = {}) {
        super();
        const url = new URL(address, document.baseURI).href, own = { waiting: [], scope: null, isOver: false, number: -1 };
        define(this, hidden, { value: own, configurable: true });
        if (!/^(blob|data):/.test(url) && new URL(url).origin !== location.origin) fail("SecurityError", "A worker of another site");
        const failed = problem => { native.note("error: in a worker: " + (problem?.message ?? problem) + traceOf(problem)); fire(this, new ErrorEvent("error", { message: "Uncaught " + problem, error: problem, filename: url, cancelable: true })); };
        fetch(url).then(answer => { if (!answer.ok) throw new TypeError("The worker did not come"); return answer.text(); }).then(text => {
            if (own.isOver) return;
            const [number, home] = native.makeRealm(), scope = new EventTarget(), timers_ = new Set(); own.number = number; own.timers = timers_;
            addHandlers(scope, ["message", "messageerror", "error"]);
            const start = (call, pause, isRepeated, values) => { const made = startTimer((...n) => { if (!isRepeated) timers_.delete(made); if (own.isOver) return; try { if (typeof call === "function") call.apply(home, n); else native.runIn(number, String(call), url, false); } catch (problem) { failed(problem); } }, pause, isRepeated, values); timers_.add(made); return made; }, stop = which => { timers_.delete(+which); timers.delete(+which); };
            const lent = {};
            for (const name of ["AbortController", "AbortSignal", "Blob", "File", "FileReader", "FormData", "Headers", "Request", "Response", "URL", "URLSearchParams", "TextEncoder", "TextDecoder", "WebAssembly", "Event", "EventTarget", "MessageEvent", "ErrorEvent", "CustomEvent", "MessageChannel", "BroadcastChannel", "DOMException", "ImageData", "ImageBitmap", "createImageBitmap", "OffscreenCanvas", "Path2D", "ReadableStream", "WebSocket", "XMLHttpRequest", "EventSource", "crypto", "performance", "console", "queueMicrotask", "atob", "btoa", "DOMMatrix", "DOMPoint"]) if (window[name] !== undefined) lent[name] = window[name];
            const { userAgent, language, languages, platform, hardwareConcurrency, onLine } = navigator, place = new URL(url);
            Object.assign(lent, {
                self: home, name: String(options.name ?? ""), navigator: { userAgent, language, languages, platform, hardwareConcurrency, onLine }, location: { href: url, origin: place.origin, protocol: place.protocol, host: place.host, hostname: place.hostname, port: place.port, pathname: place.pathname, search: place.search, hash: place.hash, toString: () => url }, origin: location.origin, isSecureContext: window.isSecureContext, crossOriginIsolated: false,
                fetch: (from, init) => fetch(typeof from === "string" || kindOf(from) === "String" ? new URL(from, /^blob:/.test(url) ? document.baseURI : url).href : from, init), structuredClone: (value, how) => cloned(value, new Map(), home, movedOf(how)),
                setTimeout: (call, pause, ...values) => start(call, pause, false, values), setInterval: (call, pause, ...values) => start(call, pause, true, values), clearTimeout: stop, clearInterval: stop, requestAnimationFrame: call => start(() => call.call(home, performance.now()), 16, false, []), cancelAnimationFrame: stop,
                addEventListener: (...n) => scope.addEventListener(...n), removeEventListener: (...n) => scope.removeEventListener(...n), dispatchEvent: event => scope.dispatchEvent(event), close: () => this.terminate(),
                postMessage: (data, moved) => { const name = own.decoder?.names.get(data?.id); if (name && data.type === "transcode" && data.data) try { own.decoder.names.delete(data.id); native.keep(name, pack(data.data)); } catch {} const copied = cloned(data, new Map(), window, movedOf(moved)); setTimeout(() => { if (!own.isOver) fire(this, new MessageEvent("message", { data: copied })); }, 0); },
                importScripts: (...addresses) => { for (const one of addresses) { const at = new URL(one, /^blob:/.test(url) ? document.baseURI : url).href, blob = blobs.get(at), text = /^blob:/.test(at) ? blob instanceof Blob ? new TextDecoder().decode(blob[hidden]) : null : native.fetchNow(at); if (text === null) fail("NetworkError", "The script " + at + " did not come"); native.runIn(number, text, at, false); } },
                WorkerGlobalScope: class WorkerGlobalScope {}, DedicatedWorkerGlobalScope: class DedicatedWorkerGlobalScope {}, reportError: failed
            });
            for (const name in lent) define(home, name, { value: lent[name], writable: true, configurable: true, enumerable: false });
            for (const type of ["message", "messageerror", "error"]) define(home, "on" + type, { get: () => scope["on" + type], set: call => { scope["on" + type] = call; }, configurable: true, enumerable: true });
            own.scope = scope; own.home = home; own.failed = failed; if (isDecoder(text)) own.decoder = { text, names: new Map(), first: null, base: "" };
            try { const result = native.runIn(number, text, url, options.type === "module"); if (options.type === "module") result?.catch?.(failed); } catch (problem) { failed(problem); }
            const said = Object.getOwnPropertyDescriptor(home, "onmessage"); if (typeof said?.value === "function") scope.onmessage = said.value;        // by `function onmessage`
            for (const [data, moved] of own.waiting.splice(0)) this.postMessage(data, moved);
        }).catch(failed);
    }
    postMessage(data, options) {
        const own = this[hidden], moved = movedOf(options);
        if (own.isOver) return;
        if (!own.scope) { own.waiting.push([cloned(data, new Map(), window, moved), []]); return; }
        const decoder = own.decoder;
        if (decoder && data?.type === "init" && data.transcoderBinary) { decoder.base = location.origin + native.sum(decoder.text + JSON.stringify(data.config), new Uint8Array(data.transcoderBinary)); decoder.first = cloned(data, new Map(), own.home, moved); return; }
        if (decoder?.base && data?.type === "transcode" && data.buffer) {
            const name = decoder.base + JSON.stringify(data.taskConfig ?? null) + native.sum("", new Uint8Array(data.buffer)), kept = native.recall(name);
            if (kept) try { const answer = { type: "transcode", id: data.id, data: unpack(kept) }; setTimeout(() => { if (!own.isOver) fire(this, new MessageEvent("message", { data: answer })); }, 0); return; } catch {}
            decoder.names.set(data.id, name);
            if (decoder.first) { const first = decoder.first; decoder.first = null; this.hand(first); }
        }
        this.hand(cloned(data, new Map(), own.home, moved));
    }
    hand(copied) {
        const own = this[hidden];
        setTimeout(() => { if (own.isOver) return; elsewhere = own.failed; try { fire(own.scope, new MessageEvent("message", { data: copied })); } finally { elsewhere = null; } }, 0);
    }
    terminate() { const own = this[hidden]; if (own.isOver) return; own.isOver = true; for (const one of own.timers ?? []) timers.delete(one); own.scope = own.home = null; if (own.number >= 0) native.endRealm(own.number); }
}
addHandlers(Worker.prototype, ["message", "messageerror", "error"]);
expose({ Worker });

// MARK: Sound

// What a page plays goes through nodes that lead to each other (webaudio.github.io/web-audio-api). It is mixed here in blocks, as
// this computer has it: one channel, 22050 samples a second, some of them ahead of time: more if scripts are long in coming back to it.
const SOUND_RATE = 22050, SOUND_BLOCK = 256, SOUND_AHEAD = 0.12, SOUND_AHEAD_MOST = 1.5;      // samples, and seconds
let soundAhead = SOUND_AHEAD, lastPumped = 0;
let hasTouched = false;             // nothing is heard before somebody has done something
const contexts = new Set(), touched = () => { if (hasTouched) return; hasTouched = true; for (const one of contexts) if (one[hidden].wantsStart) one.resume(); };
class AudioParam {
    constructor(value, context) { define(this, hidden, { value: { value, list: [], context } }); this.defaultValue = value; this.minValue = -3.4028234663852886e38; this.maxValue = 3.4028234663852886e38; this.automationRate = "a-rate"; }
    get value() { const own = this[hidden]; return own.list.length ? this.at(own.context.currentTime) : own.value; } set value(value) { const own = this[hidden]; own.value = +value; own.list = own.list.length ? [{ kind: "set", value: +value, time: own.context.currentTime }] : []; }
    add(one) { const { list } = this[hidden]; if (!Number.isFinite(one.value) || !(one.time >= 0)) throw new TypeError("That is no number"); let place = list.length; while (place && list[place - 1].time > one.time) place--; list.splice(place, 0, one); return this; }
    setValueAtTime(value, time) { return this.add({ kind: "set", value: +value, time: +time }); } linearRampToValueAtTime(value, time) { return this.add({ kind: "line", value: +value, time: +time }); } exponentialRampToValueAtTime(value, time) { return this.add({ kind: "curve", value: +value, time: +time }); } setTargetAtTime(value, time, constant) { return this.add({ kind: "aim", value: +value, time: +time, constant: +constant }); }
    setValueCurveAtTime(values, time, length) { values = [...values]; values.forEach((value, index) => this.add({ kind: index ? "line" : "set", value: +value, time: +time + length * index / Math.max(1, values.length - 1) })); return this; } cancelScheduledValues(time) { const own = this[hidden]; own.list = own.list.filter(one => one.time < time); return this; } cancelAndHoldAtTime(time) { const value = this.at(time); this.cancelScheduledValues(time); return this.setValueAtTime(value, time); }
    at(time) {
        const own = this[hidden]; let { value } = own, since = 0, aim = null;
        const now = when => aim ? aim.value + (value - aim.value) * (aim.constant > 0 ? Math.exp(-(when - aim.time) / aim.constant) : 0) : value;
        for (let index = 0; index < own.list.length; index++) {
            const one = own.list[index];
            if (one.kind === "line" || one.kind === "curve") {
                const from = now(Math.min(time, one.time));
                if (time < one.time) { const part = one.time > since ? (time - since) / (one.time - since) : 1; if (time < since) return from; return one.kind === "line" || !(from * one.value > 0) ? from + (one.value - from) * part : from * Math.pow(one.value / from, part); }
                value = one.value; aim = null;
            } else { if (time < one.time) break; if (one.kind === "aim") { value = now(one.time); aim = one; } else { value = one.value; aim = null; } }
            since = one.time;
        }
        if (own.list.length > 40) { while (own.list.length > 2 && own.list[1].time < time - 1 && own.list[1].kind === "set") own.list.shift(); }
        return now(time);
    }
}
class AudioNode extends EventTarget {
    constructor(context) { super(); define(this, hidden, { value: { context, from: new Set(), to: new Set(), block: -1, sound: new Float32Array(SOUND_BLOCK), isSilent: true } }); this.channelCount = 2; this.channelCountMode = "max"; this.channelInterpretation = "speakers"; this.numberOfInputs = 1; this.numberOfOutputs = 1; }
    get context() { return this[hidden].context; }
    connect(to) { if (to instanceof AudioParam) return; if (!(to instanceof AudioNode)) throw new TypeError("That is not a node for sound"); this[hidden].to.add(to); to[hidden].from.add(this); return to; }
    disconnect(to) { for (const one of to instanceof AudioNode ? [to] : [...this[hidden].to]) { this[hidden].to.delete(one); one[hidden].from.delete(this); } }
    take(block, time) { // what comes out of it
        const own = this[hidden];
        if (own.block === block) return own;
        own.block = block; own.isSilent = true;
        for (const one of own.from) { const other = one.take(block, time); if (other.isSilent) continue; const { sound } = own, more = other.sound; if (own.isSilent) sound.set(more); else for (let index = 0; index < SOUND_BLOCK; index++) sound[index] += more[index]; own.isSilent = false; }
        this.change(own, time);
        return own;
    }
    change() {}
}
class GainNode extends AudioNode {
    constructor(context, options = {}) { super(context); this.gain = new AudioParam(options.gain ?? 1, context); }
    change(own, time) { if (own.isSilent) return; const { sound } = own, end = this.gain.at(time + SOUND_BLOCK / SOUND_RATE); let level = this.gain.at(time); if (level === 1 && end === 1) return; if (level === 0 && end === 0) { own.isSilent = true; return; } const step = (end - level) / SOUND_BLOCK; for (let index = 0; index < SOUND_BLOCK; index++) { sound[index] *= level; level += step; } }
}
class AudioBuffer {
    constructor({ numberOfChannels = 1, length, sampleRate }, key, channels) { if (!(length > 0) || !(sampleRate > 0)) fail("NotSupportedError", "A sound of that size"); define(this, hidden, { value: { channels: key === hidden ? channels : Array.from({ length: numberOfChannels }, () => new Float32Array(length)) } }); this.numberOfChannels = numberOfChannels; this.length = length; this.sampleRate = sampleRate; this.duration = length / sampleRate; }
    getChannelData(index) { const found = this[hidden].channels[index]; if (!found) fail("IndexSizeError", "There is no such channel"); return found; } copyFromChannel(to, index, start = 0) { to.set(this.getChannelData(index).subarray(start, start + to.length)); } copyToChannel(from, index, start = 0) { this.getChannelData(index).set(from.subarray(0, this.length - start), start); }
}
class AudioScheduledSourceNode extends AudioNode {
    constructor(context) { super(context); this.numberOfInputs = 0; Object.assign(this[hidden], { start: -1, stop: Infinity, isOver: false, place: 0 }); }
    begin(when) { const own = this[hidden]; if (own.start >= 0) fail("InvalidStateError", "It was started already"); own.start = Math.max(+when || 0, own.context.currentTime); own.context[hidden].sources.add(this); pump(); }
    stop(when = 0) { const own = this[hidden]; if (own.start < 0) fail("InvalidStateError", "It was not started"); own.stop = Math.max(+when || 0, own.context.currentTime); }
    end() { const own = this[hidden]; if (own.isOver) return; own.isOver = true; own.context[hidden].sources.delete(this); setTimeout(() => fire(this, new Event("ended")), Math.max(0, own.context[hidden].written - own.context.currentTime) * 1000); }
    change(own, time) {
        own.isSilent = true;
        if (own.start < 0 || own.isOver) return;
        const first = Math.max(0, Math.ceil((own.start - time) * SOUND_RATE)), last = Math.min(SOUND_BLOCK, Math.ceil((own.stop - time) * SOUND_RATE));
        if (first < SOUND_BLOCK && last > first) { own.sound.fill(0); own.isSilent = false; if (!this.make(own, first, last, time)) this.end(); }
        if (last < SOUND_BLOCK) this.end();
    }
}
addHandlers(AudioScheduledSourceNode.prototype, ["ended"]);
class AudioBufferSourceNode extends AudioScheduledSourceNode {
    constructor(context, options = {}) { super(context); this.buffer = options.buffer ?? null; this.playbackRate = new AudioParam(options.playbackRate ?? 1, context); this.detune = new AudioParam(options.detune ?? 0, context); this.loop = !!options.loop; this.loopStart = options.loopStart ?? 0; this.loopEnd = options.loopEnd ?? 0; }
    start(when = 0, offset = 0, length) { const own = this[hidden]; own.place = Math.max(0, +offset || 0) * (this.buffer?.sampleRate ?? 0); this.begin(when); if (length !== undefined) own.stop = own.start + +length; }
    make(own, first, last, time) {
        const { buffer } = this; if (!buffer) return false;
        const { channels } = buffer[hidden], count = channels[0].length, share = 1 / channels.length, { sound } = own, step = buffer.sampleRate / SOUND_RATE * this.playbackRate.at(time) * Math.pow(2, this.detune.at(time) / 1200);
        let place, start = 0, end = count;
        if (this.loop) { start = this.loopStart * buffer.sampleRate; end = this.loopEnd > this.loopStart ? Math.min(count, this.loopEnd * buffer.sampleRate) : count; if (!(end > start)) { start = 0; end = count; } }
        for (const from of channels) { // together only as they are played: a song has millions of samples
            place = own.place;
            for (let index = first; index < last; index++) {
                if (place >= end) { if (!this.loop) break; place = start + (place - start) % (end - start); }
                const whole = place | 0, part = place - whole, one = from[whole], next = whole + 1 < end ? from[whole + 1] : this.loop ? from[start | 0] : 0;
                sound[index] += (one + (next - one) * part) * share;
                place += step;
            }
        }
        own.place = place;
        return this.loop || place < end;
    }
}
class OscillatorNode extends AudioScheduledSourceNode {
    constructor(context, options = {}) { super(context); this.type = options.type ?? "sine"; this.frequency = new AudioParam(options.frequency ?? 440, context); this.detune = new AudioParam(options.detune ?? 0, context); }
    start(when = 0) { this.begin(when); } setPeriodicWave() { this.type = "custom"; }
    make(own, first, last, time) { const { sound } = own, step = this.frequency.at(time) * Math.pow(2, this.detune.at(time) / 1200) / SOUND_RATE, { type } = this; let { place } = own; for (let index = first; index < last; index++) { sound[index] = type === "square" ? place < 0.5 ? 1 : -1 : type === "sawtooth" ? place < 0.5 ? 2 * place : 2 * place - 2 : type === "triangle" ? place < 0.25 ? 4 * place : place < 0.75 ? 2 - 4 * place : 4 * place - 4 : Math.sin(place * 2 * Math.PI); place += step; place -= Math.floor(place); } own.place = place; return true; }
}
class ConstantSourceNode extends AudioScheduledSourceNode { constructor(context, options = {}) { super(context); this.offset = new AudioParam(options.offset ?? 1, context); } start(when = 0) { this.begin(when); } make(own, first, last, time) { own.sound.fill(this.offset.at(time), first, last); return true; } }
class BiquadFilterNode extends AudioNode {
    constructor(context, options = {}) { super(context); this.type = options.type ?? "lowpass"; this.frequency = new AudioParam(options.frequency ?? 350, context); this.detune = new AudioParam(options.detune ?? 0, context); this.Q = new AudioParam(options.Q ?? 1, context); this.gain = new AudioParam(options.gain ?? 0, context); this[hidden].kept = [0, 0, 0, 0]; }
    change(own, time) {
        if (own.isSilent) { own.kept.fill(0); return; }
        const w = 2 * Math.PI * Math.min(0.499, Math.max(1e-5, this.frequency.at(time) * Math.pow(2, this.detune.at(time) / 1200) / SOUND_RATE)), q = this.Q.at(time), { type } = this, isPass = type === "lowpass" || type === "highpass", c = Math.cos(w), s = Math.sin(w), alpha = s / (2 * (isPass ? Math.pow(10, q / 20) : Math.max(1e-4, q))), A = Math.pow(10, this.gain.at(time) / 40), shelf = 2 * Math.sqrt(A) * s / 2 * Math.SQRT2;
        const [b0, b1, b2, a0, a1, a2] = type === "lowpass" ? [(1 - c) / 2, 1 - c, (1 - c) / 2, 1 + alpha, -2 * c, 1 - alpha] : type === "highpass" ? [(1 + c) / 2, -1 - c, (1 + c) / 2, 1 + alpha, -2 * c, 1 - alpha] : type === "bandpass" ? [alpha, 0, -alpha, 1 + alpha, -2 * c, 1 - alpha] : type === "notch" ? [1, -2 * c, 1, 1 + alpha, -2 * c, 1 - alpha] : type === "allpass" ? [1 - alpha, -2 * c, 1 + alpha, 1 + alpha, -2 * c, 1 - alpha] : type === "peaking" ? [1 + alpha * A, -2 * c, 1 - alpha * A, 1 + alpha / A, -2 * c, 1 - alpha / A]
            : type === "lowshelf" ? [A * (A + 1 - (A - 1) * c + shelf), 2 * A * (A - 1 - (A + 1) * c), A * (A + 1 - (A - 1) * c - shelf), A + 1 + (A - 1) * c + shelf, -2 * (A - 1 + (A + 1) * c), A + 1 + (A - 1) * c - shelf] : [A * (A + 1 + (A - 1) * c + shelf), -2 * A * (A - 1 + (A + 1) * c), A * (A + 1 + (A - 1) * c - shelf), A + 1 - (A - 1) * c + shelf, 2 * (A - 1 - (A + 1) * c), A + 1 - (A - 1) * c - shelf];
        const { sound } = own; let [x1, x2, y1, y2] = own.kept; for (let index = 0; index < SOUND_BLOCK; index++) { const x = sound[index], y = (b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2) / a0; x2 = x1; x1 = x; y2 = y1; y1 = y; sound[index] = y; } own.kept = Number.isFinite(y1) ? [x1, x2, y1, y2] : [0, 0, 0, 0];
    }
    getFrequencyResponse() {}
}
class DelayNode extends AudioNode {
    constructor(context, options = {}) { super(context); this.delayTime = new AudioParam(options.delayTime ?? 0, context); this[hidden].store = new Float32Array(Math.ceil((options.maxDelayTime ?? 1) * SOUND_RATE) + SOUND_BLOCK + 1); this[hidden].place = 0; }
    change(own, time) { const { store, sound } = own, size = store.length, back = Math.min(size - 1, Math.max(0, Math.round(this.delayTime.at(time) * SOUND_RATE))); for (let index = 0; index < SOUND_BLOCK; index++) { store[own.place] = own.isSilent ? 0 : sound[index]; sound[index] = store[(own.place - back + size) % size]; own.place = (own.place + 1) % size; } own.isSilent = false; }
}
class StereoPannerNode extends AudioNode { constructor(context, options = {}) { super(context); this.pan = new AudioParam(options.pan ?? 0, context); } }
class PannerNode extends AudioNode { constructor(context) { super(context); for (const name of ["positionX", "positionY", "positionZ", "orientationX", "orientationY", "orientationZ"]) this[name] = new AudioParam(0, context); this.panningModel = "equalpower"; this.distanceModel = "inverse"; this.refDistance = 1; this.maxDistance = 10000; this.rolloffFactor = 1; } setPosition() {} setOrientation() {} }
class DynamicsCompressorNode extends AudioNode { constructor(context) { super(context); for (const [name, value] of [["threshold", -24], ["knee", 30], ["ratio", 12], ["attack", 0.003], ["release", 0.25]]) this[name] = new AudioParam(value, context); this.reduction = 0; } }
class ConvolverNode extends AudioNode { constructor(context) { super(context); this.buffer = null; this.normalize = true; } }
class WaveShaperNode extends AudioNode { constructor(context) { super(context); this.curve = null; this.oversample = "none"; } change(own) { const { curve } = this, { sound } = own; if (!curve || own.isSilent) return; for (let index = 0; index < SOUND_BLOCK; index++) { const at = (Math.max(-1, Math.min(1, sound[index])) + 1) / 2 * (curve.length - 1), whole = Math.min(curve.length - 2, at | 0); sound[index] = curve[whole] + (curve[whole + 1] - curve[whole]) * (at - whole); } } }
class AnalyserNode extends AudioNode { constructor(context) { super(context); this.fftSize = 2048; this.minDecibels = -100; this.maxDecibels = -30; this.smoothingTimeConstant = 0.8; } get frequencyBinCount() { return this.fftSize / 2; } getByteFrequencyData(to) { to.fill(0); } getFloatFrequencyData(to) { to.fill(-Infinity); } getByteTimeDomainData(to) { const { sound, isSilent } = this[hidden]; for (let index = 0; index < to.length; index++) to[index] = isSilent ? 128 : 128 + 127 * sound[index % SOUND_BLOCK]; } getFloatTimeDomainData(to) { const { sound, isSilent } = this[hidden]; for (let index = 0; index < to.length; index++) to[index] = isSilent ? 0 : sound[index % SOUND_BLOCK]; } }
class AudioDestinationNode extends AudioNode { constructor(context) { super(context); this.numberOfOutputs = 0; this.maxChannelCount = 2; } }
class ThroughNode extends AudioNode {}
// Sounds that a page's own scripts make. They have a world of their own, as a worker's, and are asked for 128 samples at a time,
// 44100 a second, as the page is told: two of them are one here.
const WORKLET_RATE = 44100, WORKLET_BLOCK = 128;
const failedInWorklet = problem => native.note("error: in an AudioWorklet: " + (problem?.message ?? problem) + traceOf(problem));
class AudioWorklet {
    constructor() { define(this, hidden, { value: { number: -1, home: null, kinds: new Map(), modules: new Map(), frame: 0, port: null } }); }
    addModule(address) {
        const own = this[hidden], { kinds, modules } = own, url = new URL(address, document.baseURI).href;
        if (!modules.has(url)) modules.set(url, fetch(url).then(answer => { if (!answer.ok) fail("AbortError", "The module " + url + " did not come"); return answer.text(); }).then(text => {
            if (!own.home) {
                [own.number, own.home] = native.makeRealm();
                const lent = {
                    console, WebAssembly: window.WebAssembly, sampleRate: WORKLET_RATE, AudioWorkletGlobalScope: class AudioWorkletGlobalScope {}, AudioWorkletProcessor: class AudioWorkletProcessor { constructor() { this.port = own.port; } },
                    registerProcessor: (name, kind) => { if (kinds.has(name)) fail("NotSupportedError", "There is a processor " + name + " already"); if (typeof kind !== "function") throw new TypeError("That is not a processor"); kinds.set(name, kind); }
                };
                for (const name in lent) define(own.home, name, { value: lent[name], writable: true, configurable: true, enumerable: false });
                define(own.home, "currentFrame", { get: () => own.frame, configurable: true }); define(own.home, "currentTime", { get: () => own.frame / WORKLET_RATE, configurable: true });
            }
            return native.runIn(own.number, text, url, true);
        }));
        return modules.get(url).then(() => {});
    }
}
class AudioWorkletNode extends AudioNode {
    constructor(context, name, options = {}) {
        super(context);
        const own = this[hidden], world = context.audioWorklet[hidden], Kind = world.kinds.get(name), { home } = world;
        if (!Kind) fail("InvalidStateError", "There is no processor " + name);
        const { numberOfInputs = 1, numberOfOutputs = 1, outputChannelCount, parameterData = {} } = options, block = () => new home.Float32Array(WORKLET_BLOCK);
        this.numberOfInputs = numberOfInputs; this.numberOfOutputs = numberOfOutputs;
        this.parameters = new Map([...Kind.parameterDescriptors ?? []].map(one => [one.name, new AudioParam(parameterData[one.name] ?? one.defaultValue ?? 0, context)]));
        const ports = [0, 1].map(() => Object.assign(new EventTarget(), { start() {}, close() {} })), link = (from, to, where, told) => { from.postMessage = (data, moved) => { const copied = cloned(data, new Map(), where, movedOf(moved)); setTimeout(() => { elsewhere = told; try { fire(to, new MessageEvent("message", { data: copied })); } finally { elsewhere = null; } }, 0); }; };
        for (const one of ports) addHandlers(one, ["message", "messageerror"]);
        link(ports[0], ports[1], home, failedInWorklet); link(ports[1], ports[0], window, null); this.port = ports[0];
        Object.assign(own, { world, isOver: false, inputs: Array.from({ length: numberOfInputs }, () => [block()]), outputs: Array.from({ length: numberOfOutputs }, (_, index) => Array.from({ length: outputChannelCount?.[index] ?? 1 }, block)), values: {} });
        for (const one of this.parameters.keys()) own.values[one] = new home.Float32Array(1);
        world.port = ports[1];
        try { own.processor = new Kind(cloned({ numberOfInputs, numberOfOutputs, outputChannelCount, parameterData, processorOptions: options.processorOptions }, new Map(), home)); } catch (problem) { this.failed(problem); return; } finally { world.port = null; }
        context[hidden].sources.add(this); pump();
    }
    end() { const own = this[hidden]; own.isOver = true; own.context[hidden].sources.delete(this); }
    failed(problem) { this.end(); failedInWorklet(problem); setTimeout(() => fire(this, new ErrorEvent("processorerror", { message: String(problem) })), 0); }
    change(own, time) {
        const { sound, world, inputs, outputs, values, processor } = own, given = own.isSilent ? inputs.map(() => []) : inputs, half = WORKLET_BLOCK / 2, first = Math.round(time * WORKLET_RATE / WORKLET_BLOCK) * WORKLET_BLOCK;
        const hasInput = !own.isSilent;
        own.isSilent = true;
        if (own.isOver) return;
        for (let start = 0; start < SOUND_BLOCK; start += half) {
            world.frame = first + start * 2;
            if (hasInput && inputs.length) { const to = inputs[0][0]; for (let index = 0; index < WORKLET_BLOCK; index++) to[index] = sound[start + (index >> 1)]; }
            for (const channels of outputs) for (const one of channels) one.fill(0);
            for (const [name, param] of this.parameters) values[name][0] = param.at(time + start / SOUND_RATE);
            let goesOn; try { goesOn = processor.process(given, outputs, values); } catch (problem) { this.failed(problem); own.isSilent = true; return; }
            sound.fill(0, start, start + half);
            if (outputs.length) { const channels = outputs[0], share = 0.5 / channels.length; for (const from of channels) for (let index = 0; index < half; index++) sound[start + index] += (from[index * 2] + from[index * 2 + 1]) * share; own.isSilent = false; }
            if (!goesOn && !own.from.size) { this.end(); sound.fill(0, start + half); return; }
        }
    }
}
addHandlers(AudioWorkletNode.prototype, ["processorerror"]);
// Sounds as files have them: WAV, of whole numbers or floats, read here, and Opus, which Sound.c reads.
const readSound = bytes => {
    const view = new DataView(bytes), word = at => String.fromCharCode(...new Uint8Array(bytes, at, 4)); let place = 12, form = null;
    if (bytes.byteLength < 44 || word(0) !== "RIFF" || word(8) !== "WAVE") return null;
    while (place + 8 <= bytes.byteLength) {
        const name = word(place), size = Math.min(view.getUint32(place + 4, true), bytes.byteLength - place - 8), at = place + 8;
        if (name === "fmt ") form = { kind: view.getUint16(at, true) === 0xFFFE ? view.getUint16(at + 24, true) : view.getUint16(at, true), channels: view.getUint16(at + 2, true), rate: view.getUint32(at + 4, true), bits: view.getUint16(at + 14, true) };
        if (name === "data" && form) {
            const { kind, channels, rate, bits } = form, step = bits / 8, length = Math.floor(size / step / channels); if (!length || !channels || channels > 32 || !(kind === 1 && /^(8|16|24|32)$/.test(bits) || kind === 3 && bits === 32)) return null;
            const made = new AudioBuffer({ numberOfChannels: channels, length, sampleRate: rate });
            for (let channel = 0; channel < channels; channel++) { const to = made.getChannelData(channel); for (let index = 0, from = at + channel * step; index < length; index++, from += step * channels) to[index] = kind === 3 ? view.getFloat32(from, true) : bits === 16 ? view.getInt16(from, true) / 32768 : bits === 8 ? (view.getUint8(from) - 128) / 128 : bits === 24 ? (view.getInt8(from + 2) * 65536 + view.getUint16(from, true)) / 8388608 : view.getInt32(from, true) / 2147483648; }
            return made;
        }
        place = at + size + (size & 1);
    }
    return null;
};
class BaseAudioContext extends EventTarget {
    constructor() { super(); define(this, hidden, { value: { state: "suspended", past: 0, since: 0, written: 0, block: 0, sources: new Set(), wantsStart: true } }); this.sampleRate = WORKLET_RATE; this.audioWorklet = new AudioWorklet(); this.destination = new AudioDestinationNode(this); this.listener = { setPosition() {}, setOrientation() {} }; for (const name of ["positionX", "positionY", "positionZ", "forwardX", "forwardY", "forwardZ", "upX", "upY", "upZ"]) this.listener[name] = new AudioParam(0, this); }
    get state() { return this[hidden].state; } get currentTime() { const own = this[hidden]; return own.state === "running" ? own.past + (performance.now() - own.since) / 1000 : own.past; }
    createGain() { return new GainNode(this); } createBufferSource() { return new AudioBufferSourceNode(this); } createOscillator() { return new OscillatorNode(this); } createConstantSource() { return new ConstantSourceNode(this); } createBiquadFilter() { return new BiquadFilterNode(this); } createDelay(maxDelayTime = 1) { return new DelayNode(this, { maxDelayTime }); } createStereoPanner() { return new StereoPannerNode(this); } createPanner() { return new PannerNode(this); } createDynamicsCompressor() { return new DynamicsCompressorNode(this); } createConvolver() { return new ConvolverNode(this); } createWaveShaper() { return new WaveShaperNode(this); } createAnalyser() { return new AnalyserNode(this); } createChannelSplitter() { return new ThroughNode(this); } createChannelMerger() { return new ThroughNode(this); } createPeriodicWave() { return {}; }
    createBuffer(numberOfChannels, length, sampleRate) { return new AudioBuffer({ numberOfChannels, length, sampleRate }); }
    decodeAudioData(bytes, done, failed) { const result = new Promise((yes, no) => { if (kindOf(bytes) !== "ArrayBuffer") throw new TypeError("That is not an ArrayBuffer"); const found = readSound(bytes), number = found ? -1 : native.readSoundFile(bytes), wrong = text => no(new DOMException(text, "EncodingError"));
        if (found) yes(found); else if (number < 0) wrong("A sound of this kind is not known here"); else { const look = () => { const parts = native.soundOfFile(number); if (parts === undefined) startTimer(look, 5, false, []); else if (!parts) wrong("This sound is broken"); else { const [sampleRate, ...bytes] = parts, channels = bytes.map(one => new Float32Array(one)); yes(new AudioBuffer({ numberOfChannels: channels.length, length: channels[0].length, sampleRate }, hidden, channels)); } }; look(); } }); if (done || failed) result.then(done, failed ?? (() => {})); return result; }
}
class AudioContext extends BaseAudioContext {
    constructor() { super(); contexts.add(this); this.baseLatency = SOUND_BLOCK / SOUND_RATE; this.outputLatency = SOUND_AHEAD; if (hasTouched) setTimeout(() => { if (this[hidden].wantsStart) this.resume(); }, 0); }
    become(state) { const own = this[hidden]; if (own.state === state) return; own.past = this.currentTime; own.since = performance.now(); own.state = state; own.written = own.past; setTimeout(() => simple(this, "statechange"), 0); pump(); }
    resume() { const own = this[hidden]; if (own.state === "closed") return Promise.reject(new DOMException("It is closed", "InvalidStateError")); own.wantsStart = true; if (hasTouched) this.become("running"); return Promise.resolve(); } suspend() { this[hidden].wantsStart = false; if (this.state !== "closed") this.become("suspended"); return Promise.resolve(); } close() { this[hidden].wantsStart = false; this.become("closed"); contexts.delete(this); const { number } = this.audioWorklet[hidden]; if (number >= 0) native.endRealm(number); return Promise.resolve(); }
}
addHandlers(BaseAudioContext.prototype, ["statechange"]);
let pumping = 0;
const pump = () => { if (!pumping) pumping = startTimer(playAhead, 0, false, []); };
const playAhead = () => {
    pumping = 0;
    let isPlaying = false;
    const moment = performance.now();
    if (lastPumped) soundAhead = Math.max(SOUND_AHEAD, Math.min(SOUND_AHEAD_MOST, Math.max(soundAhead * 0.99, (moment - lastPumped) * 0.0015)));
    for (const context of contexts) {
        const own = context[hidden], now = context.currentTime, blocks = [];
        if (own.state !== "running" || !own.sources.size) continue;
        isPlaying = true;
        if (own.written < now) own.written = now;           // it was late, or has just begun
        for (; own.written < now + soundAhead; own.written += SOUND_BLOCK / SOUND_RATE) { const { sound, isSilent } = context.destination.take(++own.block, own.written), bytes = new Uint8Array(SOUND_BLOCK * 2); if (!isSilent) for (let index = 0; index < SOUND_BLOCK; index++) { const sample = Math.max(-1, Math.min(1, sound[index])) * 32767 | 0; bytes[index * 2] = sample >> 8; bytes[index * 2 + 1] = sample; } blocks.push(bytes); }
        if (blocks.length) native.playSound(new Blob(blocks)[hidden]);
    }
    lastPumped = isPlaying ? moment : 0;
    if (isPlaying && !pumping) pumping = startTimer(playAhead, 25, false, []);
};
expose({ AudioContext, webkitAudioContext: AudioContext, BaseAudioContext, AudioParam, AudioNode, GainNode, AudioBuffer, AudioScheduledSourceNode, AudioBufferSourceNode, OscillatorNode, ConstantSourceNode, BiquadFilterNode, DelayNode, StereoPannerNode, PannerNode, DynamicsCompressorNode, ConvolverNode, WaveShaperNode, AnalyserNode, AudioDestinationNode, AudioWorklet, AudioWorkletNode });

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
const ownWindow = native.windowInfo(0)[0], otherWindows = new Map();
const postToWindow = (identity, data, where, moved) => {
    const options = where == null || typeof where === "object" || typeof where === "function";
    const origin = new URL(native.address()).origin;
    let target = String(options ? where?.targetOrigin === undefined ? "/" : where.targetOrigin : where);
    if (target === "/") target = origin;
    else if (target !== "*") { try { target = new URL(target).origin; } catch { fail("SyntaxError", "The target origin is not a URL"); } }
    const copied = structuredClone(data, { transfer: movedOf(options ? where : moved) });
    if (identity === ownWindow) setTimeout(() => { if (target === "*" || target === new URL(native.address()).origin) fire(window, new MessageEvent("message", { data: copied, origin, source: window })); }, 0);
    else native.postWindow(identity, [copied, origin, ownWindow, target]);
};
const windowFor = identity => {
    if (identity === ownWindow) return window;
    if (otherWindows.has(identity)) return otherWindows.get(identity);
    const postMessage = (data, where, moved) => postToWindow(identity, data, where, moved);
    const addressOf = () => {
        const info = native.windowInfo(identity), origin = new URL(native.address()).origin;
        if (!info || origin === "null" || new URL(info[4]).origin !== origin) fail("SecurityError", "Another site's location is not accessible");
        return info[4];
    };
    const lead = (value, isInstead) => {
        const address = new URL(String(value), native.address()).href;
        addressOf();
        native.leadWindow(identity, address, isInstead);
    };
    const location = Object.freeze({
        get href() { return addressOf(); }, set href(value) { lead(value, false); },
        get origin() { return new URL(addressOf()).origin; },
        assign(value) { lead(value, false); }, replace(value) { lead(value, true); },
        toString() { return addressOf(); }
    });
    const proxy = new Proxy(Object.create(null), {
        get(own, name) {
            if (name === "postMessage") return postMessage;
            if (name === "window" || name === "self" || name === "frames") return proxy;
            if (name === "then" || name === Symbol.toStringTag) return undefined;
            const info = native.windowInfo(identity);
            if (name === "closed") return !info;
            if (name === "length") return info?.[3] ?? 0;
            if (name === "parent" || name === "top") return info ? windowFor(info[name === "parent" ? 1 : 2]) : null;
            if (name === "location") { addressOf(); return location; }
            fail("SecurityError", "Another window's properties are not accessible");
        },
        set(own, name, value) { if (name === "location") { lead(value, false); return true; } fail("SecurityError", "Another window's properties are not writable"); },
        defineProperty() { fail("SecurityError", "Another window's properties are not writable"); },
        deleteProperty() { fail("SecurityError", "Another window's properties are not writable"); },
        setPrototypeOf() { fail("SecurityError", "Another window's prototype is not writable"); }
    });
    otherWindows.set(identity, proxy);
    return proxy;
};
native.setMessageTeller(([data, origin, source, target]) => {
    if (target === "*" || target === new URL(native.address()).origin) fire(window, new MessageEvent("message", { data, origin, source: windowFor(source) }));
});
const scrollWindow = (x, y) => { const place = typeof x === "object" && x ? x.top : y; if (place !== undefined) native.scrollTo(+place || 0); };
expose({
    console, navigator, Navigator: class Navigator {}, clientInformation: navigator, MediaQueryList, matchMedia: media => new MediaQueryList(media), getComputedStyle, CSS, getSelection: () => selection,
    scrollTo: scrollWindow, scroll: scrollWindow, scrollBy(x, y) { scrollWindow(0, window.scrollY + ((typeof x === "object" && x ? x.top : y) || 0)); },
    alert(text = "") { native.say(String(text)); }, confirm: text => native.ask(String(text ?? "")), prompt: () => null, print() {}, open(address) { if (address) location.href = address; return null; }, close() {}, focus() {}, blur() {}, stop() {}, moveTo() {}, resizeTo() {},
    postMessage(data, where, moved) { postToWindow(ownWindow, data, where, moved); },
    name: "", status: "", closed: false, length: 0, opener: null, frameElement: null, isSecureContext: native.address().startsWith("https:"), origin: location.origin, devicePixelRatio: native.view()[3], screenX: 0, screenY: 0, screenLeft: 0, screenTop: 0, external: {}, chrome: undefined, scrollbars: { visible: true }, visualViewport: Object.assign(new EventTarget(), { scale: 1, offsetLeft: 0, offsetTop: 0, get width() { return window.innerWidth; }, get height() { return window.innerHeight; }, get pageTop() { return window.scrollY; } })
});
delete window.chrome;
expose({ MessageChannel: class MessageChannel { constructor() { const make = () => Object.assign(new EventTarget(), { start() {}, close() {} }), [one, other] = [make(), make()], link = (from, to) => { from.postMessage = (data, moved) => { const copied = structuredClone(data, { transfer: movedOf(moved) }); setTimeout(() => { const event = new MessageEvent("message", { data: copied }); fire(to, event); }, 0); }; addHandlers(from, ["message"]); }; link(one, other); link(other, one); this.port1 = one; this.port2 = other; } }, BroadcastChannel: class BroadcastChannel extends EventTarget { constructor(name) { super(); this.name = name; } postMessage() {} close() {} } });
for (const name of ["window", "self", "frames"]) define(window, name, { value: window, configurable: true, writable: name !== "window", enumerable: true });
for (const [name, index] of [["parent", 1], ["top", 2]]) define(window, name, { get() { return windowFor(native.windowInfo(0)[index]); }, configurable: true, enumerable: true });
define(window, "length", { get() { return native.windowInfo(0)[3]; }, configurable: true, enumerable: true });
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
let holder = null;      // the element that gets what the pointer does wherever it is, until the button is up
for (const type of ["keydown", "mousedown", "pointerdown", "touchstart", "click"]) window.addEventListener(type, event => { if (event.isTrusted) touched(); }, true);
native.setTeller((target, type, x, y, button, clicks, modifiers, key, code, text, down, other) => {
    if (holder && !holder.isConnected) holder = null;
    if (holder && /^pointer(move|up)$/.test(type)) target = holder;
    const kind = kindsOfEvents[type] ?? Event, number = keyNumbers[key] ?? (key?.length === 1 ? key.toUpperCase().charCodeAt(0) : 0);
    const event = new kind(type, { bubbles: !quiet.has(type), cancelable: !final.has(type), composed: true, view: window, detail: kind === KeyboardEvent ? 0 : clicks, repeat: kind === KeyboardEvent && !!clicks, clientX: x, clientY: y, screenX: x, screenY: y, button, buttons: /down|move/.test(type) && clicks ? 1 : 0, shiftKey: !!(modifiers & 1), ctrlKey: !!(modifiers & 2), altKey: !!(modifiers & 4), metaKey: !!(modifiers & 8), key, code, keyCode: type === "keypress" ? key?.charCodeAt(0) ?? 0 : number, which: type === "keypress" ? key?.charCodeAt(0) ?? 0 : kind === KeyboardEvent ? number : 1, charCode: type === "keypress" ? key?.charCodeAt(0) ?? 0 : 0, data: text ?? null, inputType: text ? "insertText" : "deleteContentBackward", deltaY: down, submitter: other, relatedTarget: other });
    const before = current; current = event;
    try { return fire(target ?? document, event); } finally { current = before; if (type === "pointerup" && holder) { const held = holder; holder = null; fire(held, new PointerEvent("lostpointercapture", { bubbles: true })); } }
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
