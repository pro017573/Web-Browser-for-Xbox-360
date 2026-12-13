// The browser's JavaScript layer, run once per scripted page. It provides window, document, the DOM, events, timers,
// selectors and a console on top of a handful of native functions (__n). Written for QuickJS-ng (ES2020).
extern const char *const kJsPrelude;
const char *const kJsPrelude = R"JSPRELUDE(
(function (global) {
"use strict";

var N = global.__n;
delete global.__n;

/* ---------------------------------------------------------------- reporting and console */
var warned = Object.create(null);
function unsupported(what) {
    if (!warned[what]) { warned[what] = true; N.log(2, "unsupported: " + what); }
}
function errText(e) {
    var s;
    try { s = (e && e.stack) ? String(e.stack) : String(e); } catch (x) { s = "(error could not be printed)"; }
    if (e && e.message && s.indexOf(String(e.message)) < 0) s = String(e.message) + "\n" + s;
    return s;
}
function report(e, where) { N.log(3, where + ": " + errText(e)); }
function fmt(v) {
    if (typeof v === "string") return v;
    if (v === undefined) return "undefined";
    if (v === null) return "null";
    if (typeof v === "function") return "[function " + (v.name || "anonymous") + "]";
    if (v instanceof Error) return errText(v);
    if (typeof v === "object") { try { return JSON.stringify(v); } catch (e) { return String(v); } }
    return String(v);
}
function fmtArgs(a) { var o = []; for (var i = 0; i < a.length; i++) o.push(fmt(a[i])); return o.join(" "); }
global.console = {
    log: function () { N.log(0, fmtArgs(arguments)); },
    info: function () { N.log(1, fmtArgs(arguments)); },
    debug: function () { N.log(0, fmtArgs(arguments)); },
    warn: function () { N.log(2, fmtArgs(arguments)); },
    error: function () { N.log(3, fmtArgs(arguments)); }
};

/* ---------------------------------------------------------------- addresses */
function parseUrl(u) {
    var m = /^([a-zA-Z][a-zA-Z0-9+.\-]*:)(?:\/\/([^\/?#]*))?([^?#]*)(\?[^#]*)?(#.*)?$/.exec(u);
    if (!m) return null;
    return { protocol: m[1].toLowerCase(), host: m[2] === undefined ? "" : m[2], pathname: m[3], search: m[4] || "", hash: m[5] || "" };
}
function normPath(p) {
    var segs = p.split("/"), out = [];
    for (var i = 0; i < segs.length; i++) {
        var s = segs[i], last = i === segs.length - 1;
        if (s === "..") { if (out.length > 1) out.pop(); if (last) out.push(""); }
        else if (s === ".") { if (last) out.push(""); }
        else out.push(s);
    }
    var r = out.join("/");
    return r.charAt(0) === "/" ? r : "/" + r;
}
function resolveUrl(base, rel) {
    rel = String(rel).trim();
    if (/^[a-zA-Z][a-zA-Z0-9+.\-]*:/.test(rel)) return rel;
    var b = parseUrl(base);
    if (!b) return rel;
    var origin = b.protocol + "//" + b.host;
    if (rel.slice(0, 2) === "//") return b.protocol + rel;
    if (rel === "") return origin + b.pathname + b.search;
    if (rel.charAt(0) === "#") return origin + b.pathname + b.search + rel;
    if (rel.charAt(0) === "?") return origin + b.pathname + rel;
    var cut = rel.search(/[?#]/);
    var path = cut < 0 ? rel : rel.slice(0, cut), tail = cut < 0 ? "" : rel.slice(cut);
    if (path.charAt(0) === "/") return origin + normPath(path) + tail;
    var dir = b.pathname.slice(0, b.pathname.lastIndexOf("/") + 1);
    return origin + normPath(dir + path) + tail;
}

/* ---------------------------------------------------------------- shared state */
var VOID = { area: 1, base: 1, basefont: 1, br: 1, col: 1, embed: 1, frame: 1, hr: 1, img: 1, input: 1, keygen: 1,
             link: 1, meta: 1, param: 1, source: 1, track: 1, wbr: 1 };
var nextId = 1;
var byId = Object.create(null);
var dirty = false;
var interactive = false;
var readyFired = false;
var curUrl = "about:blank";
var doc = null;
var winNode = { nodeType: 0, parentNode: null, _ls: null };
function touch() { dirty = true; }
function subclass(Child, Parent) { Child.prototype = Object.create(Parent.prototype); Child.prototype.constructor = Child; }
function baseUrl() {
    if (doc && doc.documentElement) {
        var stack = [doc.documentElement];
        while (stack.length) {
            var x = stack.pop();
            if (x.nodeType === 1 && x.localName === "base" && x._attrs.href) return resolveUrl(curUrl, x._attrs.href);
            for (var i = x.childNodes.length - 1; i >= 0; i--) stack.push(x.childNodes[i]);
        }
    }
    return curUrl;
}

/* ---------------------------------------------------------------- events */
function addListener(node, type, fn, opts) {
    if (!fn) return;
    type = String(type);
    var capture = opts === true || !!(opts && typeof opts === "object" && opts.capture);
    var once = !!(opts && typeof opts === "object" && opts.once);
    var ls = node._ls || (node._ls = Object.create(null));
    var list = ls[type] || (ls[type] = []);
    for (var i = 0; i < list.length; i++) if (list[i].fn === fn && list[i].capture === capture) return;
    list.push({ fn: fn, capture: capture, once: once });
    interactive = true;
}
function removeListener(node, type, fn, opts) {
    var capture = opts === true || !!(opts && typeof opts === "object" && opts.capture);
    var list = node._ls && node._ls[String(type)];
    if (!list) return;
    for (var i = 0; i < list.length; i++) {
        if (list[i].fn === fn && list[i].capture === capture) { list.splice(i, 1); return; }
    }
}
function Event(type, init) {
    this.type = String(type);
    init = init || {};
    this.bubbles = !!init.bubbles;
    this.cancelable = !!init.cancelable;
    this.composed = !!init.composed;
    this.defaultPrevented = false;
    this.target = null;
    this.currentTarget = null;
    this.eventPhase = 0;
    this.timeStamp = N.now();
    this.isTrusted = false;
    this._stop = false;
    this._stopImm = false;
}
Event.prototype.preventDefault = function () { if (this.cancelable) this.defaultPrevented = true; };
Event.prototype.stopPropagation = function () { this._stop = true; };
Event.prototype.stopImmediatePropagation = function () { this._stop = true; this._stopImm = true; };
function copyInit(ev, init, keys, defaults) {
    for (var i = 0; i < keys.length; i++) ev[keys[i]] = (init && keys[i] in init) ? init[keys[i]] : defaults[i];
}
function UIEvent(type, init) { Event.call(this, type, init); copyInit(this, init, ["detail", "view"], [0, null]); }
subclass(UIEvent, Event);
function MouseEvent(type, init) {
    UIEvent.call(this, type, init);
    copyInit(this, init, ["clientX", "clientY", "screenX", "screenY", "button", "buttons", "ctrlKey", "shiftKey", "altKey", "metaKey", "relatedTarget"],
             [0, 0, 0, 0, 0, 0, false, false, false, false, null]);
    this.pageX = this.clientX; this.pageY = this.clientY; this.x = this.clientX; this.y = this.clientY;
}
subclass(MouseEvent, UIEvent);
function PointerEvent(type, init) { MouseEvent.call(this, type, init); copyInit(this, init, ["pointerId", "pointerType", "isPrimary"], [1, "mouse", true]); }
subclass(PointerEvent, MouseEvent);
function KeyboardEvent(type, init) {
    UIEvent.call(this, type, init);
    copyInit(this, init, ["key", "code", "keyCode", "ctrlKey", "shiftKey", "altKey", "metaKey", "repeat"], ["", "", 0, false, false, false, false, false]);
}
subclass(KeyboardEvent, UIEvent);
function CustomEvent(type, init) { Event.call(this, type, init); this.detail = (init && "detail" in init) ? init.detail : null; }
subclass(CustomEvent, Event);

function pathOf(target) {
    var p = [], n = target;
    while (n) { p.push(n); n = n.parentNode; }
    if (p[p.length - 1] === doc) p.push(winNode);
    return p;
}
function inlineHandler(node, ev, self) {
    var f = node["_on_" + ev.type];
    var ret;
    try {
        if (typeof f === "function") {
            ret = f.call(self, ev);
        } else if (node.nodeType === 1) {
            var code = node._attrs["on" + ev.type];
            if (code !== undefined) {
                var cache = node._inl || (node._inl = Object.create(null));
                var c = cache[ev.type];
                if (!c || c.src !== code) {
                    c = cache[ev.type] = { src: code, fn: null };
                    try { c.fn = new Function("event", code); } catch (e) { report(e, "inline on" + ev.type + " attribute (syntax)"); }
                }
                if (c.fn) ret = c.fn.call(self, ev);
            }
        }
    } catch (e) { report(e, "on" + ev.type + " handler"); }
    if (ret === false) ev.preventDefault();
}
function invoke(node, ev, phase) {
    var self = node === winNode ? global : node;
    ev.currentTarget = self;
    var list = node._ls && node._ls[ev.type];
    if (list && list.length) {
        list = list.slice();
        for (var i = 0; i < list.length; i++) {
            var l = list[i];
            if (phase === true && !l.capture) continue;
            if (phase === false && l.capture) continue;
            if (l.once) removeListener(node, ev.type, l.fn, l.capture);
            try {
                if (typeof l.fn === "function") l.fn.call(self, ev);
                else if (l.fn && typeof l.fn.handleEvent === "function") l.fn.handleEvent(ev);
            } catch (e) { report(e, "listener for '" + ev.type + "'"); }
            if (ev._stopImm) return;
        }
    }
    if (phase !== true) inlineHandler(node, ev, self);
}
function dispatch(target, ev) {
    ev.target = target === winNode ? global : target;
    var path = pathOf(target), i;
    ev.eventPhase = 1;
    for (i = path.length - 1; i > 0 && !ev._stop; i--) invoke(path[i], ev, true);
    if (!ev._stop) { ev.eventPhase = 2; invoke(path[0], ev, null); }
    if (ev.bubbles) { ev.eventPhase = 3; for (i = 1; i < path.length && !ev._stop; i++) invoke(path[i], ev, false); }
    ev.currentTarget = null;
    ev.eventPhase = 0;
    return !ev.defaultPrevented;
}
var HANDLER_TYPES = ["click", "dblclick", "mousedown", "mouseup", "mousemove", "mouseover", "mouseout", "pointerdown", "pointerup",
    "keydown", "keyup", "keypress", "input", "change", "submit", "focus", "blur", "load", "error", "scroll", "resize",
    "contextmenu", "touchstart", "touchend", "wheel", "readystatechange", "hashchange", "popstate"];
function defineHandlers(target, holder) {
    HANDLER_TYPES.forEach(function (t) {
        Object.defineProperty(target, "on" + t, {
            configurable: true,
            get: function () { return (holder || this)["_on_" + t] || null; },
            set: function (f) { (holder || this)["_on_" + t] = (typeof f === "function") ? f : null; if (f) interactive = true; }
        });
    });
}

/* ---------------------------------------------------------------- nodes */
function EventTarget() {}
EventTarget.prototype.addEventListener = function (t, f, o) { addListener(this, t, f, o); };
EventTarget.prototype.removeEventListener = function (t, f, o) { removeListener(this, t, f, o); };
EventTarget.prototype.dispatchEvent = function (ev) { return dispatch(this, ev); };

function Node() {}
subclass(Node, EventTarget);
defineHandlers(Node.prototype, null);
function initNode(n, type) { n.nodeType = type; n.parentNode = null; n.childNodes = []; n._xbid = 0; n._ls = null; }
function Text(data) { initNode(this, 3); this.data = String(data); }
function Comment(data) { initNode(this, 8); this.data = String(data); }
function Element(name) { initNode(this, 1); this.localName = name; this._attrs = Object.create(null); this._sm = null; this._cl = null; }
function Document() { initNode(this, 9); this.documentElement = null; this.readyState = "loading"; this._cur = null; }
function DocumentFragment() { initNode(this, 11); }
subclass(Text, Node); subclass(Comment, Node); subclass(Element, Node); subclass(Document, Node); subclass(DocumentFragment, Node);

function isConnected(n) { for (; n; n = n.parentNode) if (n === doc) return true; return false; }
function register(n) {
    var stack = [n];
    while (stack.length) {
        var x = stack.pop();
        if (x.nodeType === 1) { if (!x._xbid) x._xbid = nextId++; byId[x._xbid] = x; }
        for (var i = 0; i < x.childNodes.length; i++) stack.push(x.childNodes[i]);
    }
}
function unregister(n) {
    var stack = [n];
    while (stack.length) {
        var x = stack.pop();
        if (x.nodeType === 1 && x._xbid) delete byId[x._xbid];
        for (var i = 0; i < x.childNodes.length; i++) stack.push(x.childNodes[i]);
    }
}
function scriptsInserted(n) {
    var stack = [n];
    while (stack.length) {
        var x = stack.pop();
        if (x.nodeType === 1 && x.localName === "script" && !x._queued) queueScript(x);
        for (var i = x.childNodes.length - 1; i >= 0; i--) stack.push(x.childNodes[i]);
    }
}
function textOf(n) {
    if (n.nodeType === 3 || n.nodeType === 8) return n.data;
    var s = "";
    for (var i = 0; i < n.childNodes.length; i++) {
        var c = n.childNodes[i];
        if (c.nodeType === 3) s += c.data; else if (c.nodeType === 1) s += textOf(c);
    }
    return s;
}
function toNode(x) { return (x && typeof x === "object" && x.nodeType) ? x : new Text(String(x)); }
function clearChildren(n) { while (n.childNodes.length) n.removeChild(n.childNodes[n.childNodes.length - 1]); }
function prevElem(el) {
    var p = el.parentNode; if (!p) return null;
    for (var i = p.childNodes.indexOf(el) - 1; i >= 0; i--) if (p.childNodes[i].nodeType === 1) return p.childNodes[i];
    return null;
}
function nextElem(el) {
    var p = el.parentNode; if (!p) return null;
    for (var i = p.childNodes.indexOf(el) + 1; i < p.childNodes.length; i++) if (p.childNodes[i].nodeType === 1) return p.childNodes[i];
    return null;
}

var NP = Node.prototype;
NP.insertBefore = function (child, ref) {
    if (!child || typeof child !== "object" || !child.nodeType) throw new TypeError("insertBefore: argument is not a Node");
    if (child.nodeType === 11) {
        var kids = child.childNodes.slice();
        for (var k = 0; k < kids.length; k++) this.insertBefore(kids[k], ref);
        return child;
    }
    if (child === this || child.contains(this)) throw new Error("HierarchyRequestError: a node cannot be inserted into itself");
    if (child.parentNode) child.parentNode.removeChild(child);
    var idx = ref ? this.childNodes.indexOf(ref) : this.childNodes.length;
    if (idx < 0) throw new Error("NotFoundError: the reference node is not a child of this node");
    this.childNodes.splice(idx, 0, child);
    child.parentNode = this;
    touch();
    if (isConnected(this)) { register(child); scriptsInserted(child); }
    return child;
};
NP.appendChild = function (child) { return this.insertBefore(child, null); };
NP.removeChild = function (child) {
    var i = this.childNodes.indexOf(child);
    if (i < 0) throw new Error("NotFoundError: the node is not a child of this node");
    var wasConnected = isConnected(this);
    this.childNodes.splice(i, 1);
    child.parentNode = null;
    touch();
    if (wasConnected) unregister(child);
    return child;
};
NP.replaceChild = function (neu, old) { this.insertBefore(neu, old); this.removeChild(old); return old; };
NP.contains = function (other) { for (var n = other; n; n = n.parentNode) if (n === this) return true; return false; };
NP.hasChildNodes = function () { return this.childNodes.length > 0; };
NP.getRootNode = function () { var n = this; while (n.parentNode) n = n.parentNode; return n; };
NP.cloneNode = function (deep) {
    var c;
    if (this.nodeType === 1) {
        c = new Element(this.localName);
        for (var k in this._attrs) c._attrs[k] = this._attrs[k];
    } else if (this.nodeType === 3) c = new Text(this.data);
    else if (this.nodeType === 8) c = new Comment(this.data);
    else if (this.nodeType === 11) c = new DocumentFragment();
    else return null;
    if (deep) for (var i = 0; i < this.childNodes.length; i++) c.appendChild(this.childNodes[i].cloneNode(true));
    return c;
};
Object.defineProperties(NP, {
    firstChild: { get: function () { return this.childNodes[0] || null; } },
    lastChild: { get: function () { return this.childNodes[this.childNodes.length - 1] || null; } },
    nextSibling: { get: function () { var p = this.parentNode; if (!p) return null; return p.childNodes[p.childNodes.indexOf(this) + 1] || null; } },
    previousSibling: { get: function () { var p = this.parentNode; if (!p) return null; return p.childNodes[p.childNodes.indexOf(this) - 1] || null; } },
    parentElement: { get: function () { return this.parentNode && this.parentNode.nodeType === 1 ? this.parentNode : null; } },
    ownerDocument: { get: function () { return this === doc ? null : doc; } },
    isConnected: { get: function () { return isConnected(this); } },
    children: { get: function () { return this.childNodes.filter(function (c) { return c.nodeType === 1; }); } },
    firstElementChild: { get: function () { return this.children[0] || null; } },
    lastElementChild: { get: function () { var c = this.children; return c[c.length - 1] || null; } },
    childElementCount: { get: function () { return this.children.length; } },
    nextElementSibling: { get: function () { return nextElem(this); } },
    previousElementSibling: { get: function () { return prevElem(this); } },
    nodeName: { get: function () {
        return this.nodeType === 1 ? this.localName.toUpperCase() : this.nodeType === 3 ? "#text" : this.nodeType === 8 ? "#comment" :
               this.nodeType === 9 ? "#document" : "#document-fragment"; } },
    nodeValue: { get: function () { return (this.nodeType === 3 || this.nodeType === 8) ? this.data : null; } },
    textContent: {
        get: function () { return this.nodeType === 9 ? null : textOf(this); },
        set: function (v) {
            v = (v === null || v === undefined) ? "" : String(v);
            if (this.nodeType === 3 || this.nodeType === 8) { this.data = v; touch(); return; }
            clearChildren(this);
            if (v !== "") this.appendChild(new Text(v));
        }
    }
});

/* ---------------------------------------------------------------- attributes, classes, style */
var EP = Element.prototype;
EP.getAttribute = function (n) { var v = this._attrs[String(n).toLowerCase()]; return v === undefined ? null : v; };
EP.setAttribute = function (n, v) {
    n = String(n).toLowerCase();
    this._attrs[n] = String(v);
    if (n === "style") this._sm = null;
    if (n.slice(0, 2) === "on") interactive = true;
    touch();
};
EP.removeAttribute = function (n) { n = String(n).toLowerCase(); delete this._attrs[n]; if (n === "style") this._sm = null; touch(); };
EP.hasAttribute = function (n) { return String(n).toLowerCase() in this._attrs; };
EP.getAttributeNames = function () { return Object.keys(this._attrs); };

function ClassList(el) { this._el = el; }
ClassList.prototype._t = function () { var c = this._el._attrs["class"]; return c ? c.split(/\s+/).filter(Boolean) : []; };
ClassList.prototype._s = function (t) { this._el.setAttribute("class", t.join(" ")); };
ClassList.prototype.contains = function (c) { return this._t().indexOf(String(c)) >= 0; };
ClassList.prototype.add = function () {
    var t = this._t();
    for (var i = 0; i < arguments.length; i++) { var c = String(arguments[i]); if (t.indexOf(c) < 0) t.push(c); }
    this._s(t);
};
ClassList.prototype.remove = function () {
    var t = this._t();
    for (var i = 0; i < arguments.length; i++) { var k = t.indexOf(String(arguments[i])); if (k >= 0) t.splice(k, 1); }
    this._s(t);
};
ClassList.prototype.toggle = function (c, force) {
    c = String(c);
    var has = this.contains(c), want = force === undefined ? !has : !!force;
    if (want && !has) this.add(c); else if (!want && has) this.remove(c);
    return want;
};
ClassList.prototype.item = function (i) { return this._t()[i] || null; };
ClassList.prototype.toString = function () { return this._t().join(" "); };
Object.defineProperty(ClassList.prototype, "length", { get: function () { return this._t().length; } });

function parseStyle(text) {
    var map = new Map(), cur = "", depth = 0, quote = "", parts = [], i, ch;
    for (i = 0; i < text.length; i++) {
        ch = text.charAt(i);
        if (quote) { cur += ch; if (ch === quote) quote = ""; continue; }
        if (ch === '"' || ch === "'") { quote = ch; cur += ch; continue; }
        if (ch === "(") depth++; else if (ch === ")") depth--;
        if (ch === ";" && depth <= 0) { parts.push(cur); cur = ""; continue; }
        cur += ch;
    }
    parts.push(cur);
    for (i = 0; i < parts.length; i++) {
        var idx = parts[i].indexOf(":");
        if (idx > 0) { var k = parts[i].slice(0, idx).trim().toLowerCase(); if (k) map.set(k, parts[i].slice(idx + 1).trim()); }
    }
    return map;
}
function styleText(map) { var s = []; map.forEach(function (v, k) { s.push(k + ": " + v); }); return s.join("; "); }
function styleMap(el) { return el._sm || (el._sm = parseStyle(el._attrs.style || "")); }
function styleSync(el) { var t = styleText(el._sm); if (t) el._attrs.style = t; else delete el._attrs.style; touch(); }
function kebab(p) { return p.replace(/[A-Z]/g, function (m) { return "-" + m.toLowerCase(); }); }
function makeStyle(el) {
    var api = {
        getPropertyValue: function (p) { var v = styleMap(el).get(String(p).toLowerCase()); return v === undefined ? "" : v; },
        setProperty: function (p, v) {
            p = String(p).toLowerCase(); v = String(v);
            if (v === "") styleMap(el).delete(p); else styleMap(el).set(p, v);
            styleSync(el);
        },
        removeProperty: function (p) {
            p = String(p).toLowerCase();
            var m = styleMap(el), old = m.get(p);
            m.delete(p); styleSync(el);
            return old === undefined ? "" : old;
        }
    };
    return new Proxy(api, {
        get: function (t, k) {
            if (typeof k !== "string") return t[k];
            if (k in t) return t[k];
            if (k === "cssText") return styleText(styleMap(el));
            if (k === "length") return styleMap(el).size;
            var v = styleMap(el).get(k.indexOf("-") >= 0 ? k : kebab(k));
            return v === undefined ? "" : v;
        },
        set: function (t, k, v) {
            if (typeof k !== "string") return true;
            if (k === "cssText") { el._sm = parseStyle(String(v)); styleSync(el); return true; }
            api.setProperty(kebab(k), v);
            return true;
        }
    });
}
function reflect(name, attr, resolve) {
    Object.defineProperty(EP, name, {
        configurable: true,
        get: function () { var v = this._attrs[attr]; if (v === undefined) return ""; return resolve ? resolveUrl(baseUrl(), v) : v; },
        set: function (v) { this.setAttribute(attr, v); }
    });
}
["id", "title", "alt", "type", "name", "placeholder", "target", "rel", "width", "height", "lang", "dir", "action", "method"].forEach(function (n) { reflect(n, n, false); });
reflect("className", "class", false); reflect("htmlFor", "for", false); reflect("href", "href", true); reflect("src", "src", true);
Object.defineProperties(EP, {
    tagName: { get: function () { return this.localName.toUpperCase(); } },
    classList: { get: function () { return this._cl || (this._cl = new ClassList(this)); } },
    style: { get: function () { return this._st || (this._st = makeStyle(this)); } },
    value: {
        get: function () {
            if (this._value !== undefined) return this._value;
            if (this.localName === "textarea") return textOf(this);
            var v = this._attrs.value; return v === undefined ? "" : v;
        },
        set: function (v) { this._value = String(v); }
    },
    checked: {
        get: function () { return this._checked !== undefined ? this._checked : ("checked" in this._attrs); },
        set: function (v) { this._checked = !!v; }
    },
    disabled: { get: function () { return "disabled" in this._attrs; }, set: function (v) { if (v) this.setAttribute("disabled", ""); else this.removeAttribute("disabled"); } },
    hidden: { get: function () { return "hidden" in this._attrs; }, set: function (v) { if (v) this.setAttribute("hidden", ""); else this.removeAttribute("hidden"); } },
    innerHTML: {
        get: function () { return serializeChildren(this, false); },
        set: function (html) { var kids = parseFragment(String(html)); clearChildren(this); for (var i = 0; i < kids.length; i++) this.appendChild(kids[i]); }
    },
    outerHTML: { get: function () { var out = []; ser(this, false, out); return out.join(""); } },
    offsetWidth: { get: function () { unsupported("element sizes (offsetWidth and friends report 0)"); return 0; } },
    offsetHeight: { get: function () { unsupported("element sizes (offsetWidth and friends report 0)"); return 0; } },
    clientWidth: { get: function () { unsupported("element sizes (offsetWidth and friends report 0)"); return 0; } },
    clientHeight: { get: function () { unsupported("element sizes (offsetWidth and friends report 0)"); return 0; } }
});
EP.getBoundingClientRect = function () { unsupported("getBoundingClientRect (reports zeros)"); return { x: 0, y: 0, top: 0, left: 0, right: 0, bottom: 0, width: 0, height: 0 }; };
EP.focus = function () { doc._focus = this; dispatch(this, new Event("focus")); };
EP.blur = function () { if (doc._focus === this) doc._focus = null; dispatch(this, new Event("blur")); };
EP.scrollIntoView = function () { unsupported("scrollIntoView (ignored)"); };
EP.click = function () { dispatch(this, makeMouse("click", { bubbles: true, cancelable: true })); };
EP.remove = function () { if (this.parentNode) this.parentNode.removeChild(this); };
EP.append = function () { for (var i = 0; i < arguments.length; i++) this.appendChild(toNode(arguments[i])); };
EP.prepend = function () { var ref = this.firstChild; for (var i = 0; i < arguments.length; i++) this.insertBefore(toNode(arguments[i]), ref); };
EP.before = function () { var p = this.parentNode; if (p) for (var i = 0; i < arguments.length; i++) p.insertBefore(toNode(arguments[i]), this); };
EP.after = function () { var p = this.parentNode; if (!p) return; var ref = this.nextSibling; for (var i = 0; i < arguments.length; i++) p.insertBefore(toNode(arguments[i]), ref); };
EP.replaceWith = function () { var p = this.parentNode; if (!p) return; var ref = this.nextSibling; p.removeChild(this); for (var i = 0; i < arguments.length; i++) p.insertBefore(toNode(arguments[i]), ref); };
EP.replaceChildren = function () { clearChildren(this); this.append.apply(this, arguments); };
EP.insertAdjacentHTML = function (pos, html) {
    var kids = parseFragment(String(html)), i;
    pos = String(pos).toLowerCase();
    if (pos === "beforeend") for (i = 0; i < kids.length; i++) this.appendChild(kids[i]);
    else if (pos === "afterbegin") { var first = this.firstChild; for (i = 0; i < kids.length; i++) this.insertBefore(kids[i], first); }
    else if (pos === "beforebegin" && this.parentNode) for (i = 0; i < kids.length; i++) this.parentNode.insertBefore(kids[i], this);
    else if (pos === "afterend" && this.parentNode) { var nx = this.nextSibling; for (i = 0; i < kids.length; i++) this.parentNode.insertBefore(kids[i], nx); }
};

/* ---------------------------------------------------------------- selectors */
var selCache = Object.create(null), selCount = 0;
function isIdent(c) { return /[\w\-\u00a0-\uffff]/.test(c); }
function parseNth(arg) {
    arg = arg.replace(/\s+/g, "").toLowerCase();
    if (arg === "odd") return [2, 1];
    if (arg === "even") return [2, 0];
    var m = /^([+-]?\d*)n([+-]\d+)?$/.exec(arg);
    if (m) return [m[1] === "" || m[1] === "+" ? 1 : (m[1] === "-" ? -1 : parseInt(m[1], 10)), m[2] ? parseInt(m[2], 10) : 0];
    if (/^[+-]?\d+$/.test(arg)) return [0, parseInt(arg, 10)];
    return null;
}
function nthMatches(idx, ab) { var a = ab[0], b = ab[1]; if (a === 0) return idx === b; var d = idx - b; return d % a === 0 && d / a >= 0; }
function parseSelectors(text) {
    var cached = selCache[text];
    if (cached) return cached;
    var i = 0, n = text.length;
    function fail(msg) { throw new SyntaxError("selector \"" + text + "\": " + msg); }
    function skipWs() { while (i < n && /\s/.test(text.charAt(i))) i++; }
    function ident() {
        var s = i;
        while (i < n) { var ch = text.charAt(i); if (ch === "\\") { i += 2; continue; } if (!isIdent(ch)) break; i++; }
        if (i === s) fail("expected a name at position " + s);
        return text.slice(s, i).replace(/\\(.)/g, "$1");
    }
    function compound() {
        var c = { tag: null, id: null, classes: [], attrs: [], pseudos: [], comb: " " }, any = false;
        if (text.charAt(i) === "*") { c.tag = "*"; i++; any = true; }
        else if (i < n && isIdent(text.charAt(i))) { c.tag = ident().toLowerCase(); any = true; }
        for (;;) {
            var ch = text.charAt(i);
            if (ch === "#") { i++; c.id = ident(); any = true; }
            else if (ch === ".") { i++; c.classes.push(ident()); any = true; }
            else if (ch === "[") {
                i++; skipWs();
                var name = ident().toLowerCase(), op = null, val = "";
                skipWs();
                if (text.charAt(i) !== "]") {
                    var two = text.substr(i, 2);
                    if (text.charAt(i) === "=") { op = "="; i++; }
                    else if (two === "~=" || two === "|=" || two === "^=" || two === "$=" || two === "*=") { op = two; i += 2; }
                    else fail("bad attribute selector");
                    skipWs();
                    var q = text.charAt(i);
                    if (q === '"' || q === "'") { i++; var e = text.indexOf(q, i); if (e < 0) fail("unterminated string"); val = text.slice(i, e); i = e + 1; }
                    else val = ident();
                    skipWs();
                }
                if (text.charAt(i) !== "]") fail("missing ]");
                i++; c.attrs.push({ name: name, op: op, value: val }); any = true;
            } else if (ch === ":") {
                i++;
                if (text.charAt(i) === ":") fail("pseudo-elements are not supported");
                var pn = ident().toLowerCase(), arg = null;
                if (text.charAt(i) === "(") {
                    var depth = 1, s = ++i;
                    while (i < n && depth > 0) { var cc = text.charAt(i); if (cc === "(") depth++; else if (cc === ")") depth--; i++; }
                    if (depth) fail("missing )");
                    arg = text.slice(s, i - 1).trim();
                }
                var p = { name: pn, arg: arg };
                if (pn === "not") p.list = parseSelectors(arg);
                else if (pn === "nth-child") { p.ab = parseNth(arg || ""); if (!p.ab) fail("bad :nth-child argument"); }
                else if (["first-child", "last-child", "only-child", "empty", "root", "checked", "disabled", "enabled"].indexOf(pn) < 0) fail(":" + pn + " is not supported");
                c.pseudos.push(p); any = true;
            } else break;
        }
        if (!any) fail("expected a selector at position " + i);
        return c;
    }
    var list = [];
    for (;;) {
        var parts = [], comb = " ";
        for (;;) {
            skipWs();
            var cmp = compound(); cmp.comb = comb; parts.push(cmp);
            var save = i; skipWs();
            var hadWs = i > save, ch2 = text.charAt(i);
            if (ch2 === ">" || ch2 === "+" || ch2 === "~") { comb = ch2; i++; continue; }
            if (ch2 === "," || i >= n) break;
            if (hadWs) { comb = " "; continue; }
            fail("unexpected character '" + ch2 + "' at position " + i);
        }
        list.push(parts);
        if (text.charAt(i) === ",") { i++; continue; }
        break;
    }
    if (selCount > 400) { selCache = Object.create(null); selCount = 0; }
    selCache[text] = list; selCount++;
    return list;
}
function matchSimple(el, c) {
    if (c.tag && c.tag !== "*" && el.localName !== c.tag) return false;
    if (c.id !== null && el._attrs.id !== c.id) return false;
    var k;
    if (c.classes.length) {
        var have = (el._