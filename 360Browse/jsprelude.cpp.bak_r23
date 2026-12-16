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
        set: function (v) { this._value = String(v); touch(); }
    },
    checked: {
        get: function () { return this._checked !== undefined ? this._checked : ("checked" in this._attrs); },
        set: function (v) { this._checked = !!v; touch(); }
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
        var have = (el._attrs["class"] || "").split(/\s+/);
        for (k = 0; k < c.classes.length; k++) if (have.indexOf(c.classes[k]) < 0) return false;
    }
    for (k = 0; k < c.attrs.length; k++) {
        var a = c.attrs[k], v = el._attrs[a.name];
        if (v === undefined) return false;
        if (a.op === null) continue;
        if (a.op === "=") { if (v !== a.value) return false; }
        else if (a.op === "~=") { if (v.split(/\s+/).indexOf(a.value) < 0) return false; }
        else if (a.op === "|=") { if (!(v === a.value || v.indexOf(a.value + "-") === 0)) return false; }
        else if (a.op === "^=") { if (a.value === "" || v.indexOf(a.value) !== 0) return false; }
        else if (a.op === "$=") { if (a.value === "" || v.slice(-a.value.length) !== a.value) return false; }
        else if (a.op === "*=") { if (a.value === "" || v.indexOf(a.value) < 0) return false; }
    }
    for (k = 0; k < c.pseudos.length; k++) {
        var p = c.pseudos[k];
        if (p.name === "first-child") { if (prevElem(el)) return false; }
        else if (p.name === "last-child") { if (nextElem(el)) return false; }
        else if (p.name === "only-child") { if (prevElem(el) || nextElem(el)) return false; }
        else if (p.name === "empty") { if (el.childNodes.length) return false; }
        else if (p.name === "root") { if (el.parentNode !== doc) return false; }
        else if (p.name === "checked") { if (!el.checked) return false; }
        else if (p.name === "disabled") { if (!el.disabled) return false; }
        else if (p.name === "enabled") { if (el.disabled) return false; }
        else if (p.name === "not") { if (matchList(el, p.list)) return false; }
        else if (p.name === "nth-child") {
            var idx = 1, s = prevElem(el);
            while (s) { idx++; s = prevElem(s); }
            if (!nthMatches(idx, p.ab)) return false;
        }
    }
    return true;
}
function matchParts(el, parts, i) {
    if (!matchSimple(el, parts[i])) return false;
    if (i === 0) return true;
    var comb = parts[i].comb, cur;
    if (comb === ">") { cur = el.parentNode; return !!cur && cur.nodeType === 1 && matchParts(cur, parts, i - 1); }
    if (comb === "+") { cur = prevElem(el); return !!cur && matchParts(cur, parts, i - 1); }
    if (comb === "~") { for (cur = prevElem(el); cur; cur = prevElem(cur)) if (matchParts(cur, parts, i - 1)) return true; return false; }
    for (cur = el.parentNode; cur && cur.nodeType === 1; cur = cur.parentNode) if (matchParts(cur, parts, i - 1)) return true;
    return false;
}
function matchList(el, list) {
    for (var i = 0; i < list.length; i++) if (matchParts(el, list[i], list[i].length - 1)) return true;
    return false;
}
function walk(root, fn) {
    var stack = [], i;
    for (i = root.childNodes.length - 1; i >= 0; i--) stack.push(root.childNodes[i]);
    while (stack.length) {
        var n = stack.pop();
        if (n.nodeType === 1 && fn(n) === false) return;
        for (i = n.childNodes.length - 1; i >= 0; i--) stack.push(n.childNodes[i]);
    }
}
function queryAll(root, sel, first) {
    var list = parseSelectors(String(sel)), out = [];
    walk(root, function (el) { if (matchList(el, list)) { out.push(el); if (first) return false; } });
    return out;
}
function withItem(list) { list.item = function (i) { return list[i] || null; }; return list; }
function byIdAttr(root, id) {
    var found = null;
    walk(root, function (el) { if (el._attrs.id === id) { found = el; return false; } });
    return found;
}
function findFirst(root, tag) {
    var found = null;
    walk(root, function (el) { if (el.localName === tag) { found = el; return false; } });
    return found;
}
function childTag(parent, name) {
    if (!parent) return null;
    for (var i = 0; i < parent.childNodes.length; i++) {
        var c = parent.childNodes[i];
        if (c.nodeType === 1 && c.localName === name) return c;
    }
    return null;
}
function closestTag(el, name) {
    for (var n = el; n && n.nodeType === 1; n = n.parentNode) if (n.localName === name) return n;
    return null;
}
[Element.prototype, Document.prototype, DocumentFragment.prototype].forEach(function (P) {
    P.querySelector = function (s) { return queryAll(this, s, true)[0] || null; };
    P.querySelectorAll = function (s) { return withItem(queryAll(this, s, false)); };
    P.getElementsByTagName = function (t) { return withItem(queryAll(this, String(t).toLowerCase(), false)); };
    P.getElementsByClassName = function (c) {
        var names = String(c).trim().split(/\s+/).filter(Boolean);
        if (!names.length) return withItem([]);
        return withItem(queryAll(this, names.map(function (x) { return "." + x; }).join(""), false));
    };
});
DocumentFragment.prototype.getElementById = function (id) { return byIdAttr(this, String(id)); };
EP.matches = function (s) { return matchList(this, parseSelectors(String(s))); };
EP.webkitMatchesSelector = EP.matches;
EP.closest = function (s) {
    var list = parseSelectors(String(s));
    for (var n = this; n && n.nodeType === 1; n = n.parentNode) if (matchList(n, list)) return n;
    return null;
};
Object.defineProperty(EP, "innerText", Object.getOwnPropertyDescriptor(NP, "textContent"));
Object.defineProperty(EP, "dataset", {
    get: function () {
        var el = this;
        return new Proxy({}, {
            get: function (t, k) { return typeof k === "string" ? el._attrs["data-" + kebab(k)] : undefined; },
            set: function (t, k, v) { el.setAttribute("data-" + kebab(String(k)), v); return true; },
            has: function (t, k) { return ("data-" + kebab(String(k))) in el._attrs; },
            deleteProperty: function (t, k) { el.removeAttribute("data-" + kebab(String(k))); return true; }
        });
    }
});

/* ---------------------------------------------------------------- building and serializing the tree */
function build(jsonNodes, parent) {
    var stack = [], i;
    for (i = jsonNodes.length - 1; i >= 0; i--) stack.push([jsonNodes[i], parent]);
    while (stack.length) {
        var it = stack.pop(), j = it[0], p = it[1], node;
        if (j[0] === 1) {
            node = new Element(j[1]);
            var at = j[2];
            for (var a = 0; a < at.length; a++) node._attrs[String(at[a][0]).toLowerCase()] = at[a][1];
            node.parentNode = p;
            p.childNodes.push(node);
            var kids = j[3];
            for (var k = kids.length - 1; k >= 0; k--) stack.push([kids[k], node]);
        } else if (j[0] === 3) {
            node = new Text(j[1]); node.parentNode = p; p.childNodes.push(node);
        } else {
            node = new Comment(j[1]); node.parentNode = p; p.childNodes.push(node);
        }
    }
}
function markScripts(n) {
    var stack = [n];
    while (stack.length) {
        var x = stack.pop();
        if (x.nodeType === 1 && x.localName === "script") x._queued = true; // scripts from innerHTML never run
        for (var i = 0; i < x.childNodes.length; i++) stack.push(x.childNodes[i]);
    }
}
function parseFragment(html) {
    var tmp = new DocumentFragment();
    build(JSON.parse(N.parse(html, 1)), tmp);
    var kids = tmp.childNodes.slice();
    kids.forEach(markScripts);
    return kids;
}
var RAW = { style: 1, script: 1, xmp: 1, iframe: 1, noembed: 1, noframes: 1, plaintext: 1 };
function esc(s) { return s.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;"); }
function escAttr(s) { return s.replace(/&/g, "&amp;").replace(/"/g, "&quot;"); }
function openTag(n, forPage) {
    var name = n.localName, s = "<" + name, k;
    for (k in n._attrs) {
        if (!/^[^\s"'<>\/=]+$/.test(k)) continue;
        if (forPage) {
            if (k === "data-xbid") continue;
            if (k === "value" && n._value !== undefined && name === "input") continue;
            if (k === "checked" && n._checked !== undefined) continue;
        }
        s += " " + k + '="' + escAttr(n._attrs[k]) + '"';
    }
    if (forPage) {
        if (name === "input" && n._value !== undefined) s += ' value="' + escAttr(n._value) + '"';
        if (n._checked) s += " checked";
        if (n._xbid) s += ' data-xbid="' + n._xbid + '"';
    }
    return s + ">";
}
function ser(root, forPage, out) {
    var stack = [root], i;
    while (stack.length) {
        var n = stack.pop();
        if (typeof n === "string") { out.push(n); continue; }
        var t = n.nodeType;
        if (t === 3) {
            var par = n.parentNode;
            out.push(par && par.nodeType === 1 && RAW[par.localName] ? n.data : esc(n.data));
        } else if (t === 8) {
            if (!forPage) out.push("<!--" + n.data + "-->");
        } else if (t === 11 || t === 9) {
            for (i = n.childNodes.length - 1; i >= 0; i--) stack.push(n.childNodes[i]);
        } else if (t === 1) {
            var name = n.localName;
            if (forPage && name === "noscript") continue; // scripting is on, so noscript content is not shown
            out.push(openTag(n, forPage));
            if (VOID[name]) continue;
            if (forPage && name === "script") { out.push("</script>"); continue; }
            stack.push("</" + name + ">");
            if (forPage && name === "textarea") { out.push(esc(n.value)); continue; }
            for (i = n.childNodes.length - 1; i >= 0; i--) stack.push(n.childNodes[i]);
        }
    }
}
function serializeChildren(el, forPage) {
    var out = [];
    for (var i = 0; i < el.childNodes.length; i++) ser(el.childNodes[i], forPage, out);
    return out.join("");
}
function makeMouse(type, init) { return new MouseEvent(type, init); }

/* ---------------------------------------------------------------- scripts */
function queueScript(el) {
    el._queued = true;
    var t = (el._attrs.type || "").toLowerCase();
    if ("nomodule" in el._attrs) return;
    if (t === "module") { unsupported("<script type=module> (ES modules are not supported yet; these scripts are skipped)"); return; }
    if (t !== "" && t !== "text/javascript" && t !== "application/javascript" && t !== "text/ecmascript" &&
        t !== "application/ecmascript" && t !== "text/jscript") return; // data blocks such as application/json
    var src = el._attrs.src;
    if (src !== undefined && src !== "") { N.enqueue(el._xbid, resolveUrl(baseUrl(), src), ""); return; }
    var code = textOf(el);
    if (code.trim() !== "") N.enqueue(el._xbid, "", code);
}

/* ---------------------------------------------------------------- forms and clicks */
function radioRoot(el) { return closestTag(el, "form") || doc; }
function radioGroup(el) {
    var name = el._attrs.name, out = [];
    if (!name) return out;
    walk(radioRoot(el), function (o) {
        if (o.localName === "input" && (o._attrs.type || "").toLowerCase() === "radio" && o._attrs.name === name) out.push(o);
    });
    return out;
}
function radioGroupChecked(el) {
    var g = radioGroup(el);
    for (var i = 0; i < g.length; i++) if (g[i].checked) return g[i];
    return null;
}
function setRadio(el) {
    var g = radioGroup(el);
    for (var i = 0; i < g.length; i++) g[i].checked = false;
    el.checked = true;
}
function encq(s) { return encodeURIComponent(s).replace(/%20/g, "+"); }
function formFields(form, submitter) {
    var pairs = [];
    walk(form, function (el) {
        var n = el.localName;
        if (n !== "input" && n !== "select" && n !== "textarea" && n !== "button") return;
        var name = el._attrs.name;
        if (!name || el.disabled) return;
        var type = (el._attrs.type || (n === "input" ? "text" : "")).toLowerCase();
        if (n === "button" || type === "submit" || type === "image" || type === "reset" || type === "button") {
            if (el === submitter && type !== "reset" && type !== "button") pairs.push([name, el.value]);
            return;
        }
        if (type === "checkbox" || type === "radio") {
            if (el.checked) pairs.push([name, (el._attrs.value === undefined && el._value === undefined) ? "on" : el.value]);
            return;
        }
        if (type === "file") return;
        if (n === "select") {
            var chosen = null, first = null;
            walk(el, function (o) {
                if (o.localName !== "option") return;
                if (!first) first = o;
                if ("selected" in o._attrs) { chosen = o; return false; }
            });
            chosen = chosen || first;
            if (chosen) pairs.push([name, chosen._attrs.value !== undefined ? chosen._attrs.value : textOf(chosen).trim()]);
            return;
        }
        pairs.push([name, el.value]);
    });
    return pairs;
}
function doSubmit(form, submitter) {
    var method = (form._attrs.method || "get").toLowerCase();
    if (method !== "get") {
        N.log(2, "unsupported: a " + method.toUpperCase() + " form was submitted; only GET forms can be sent for now, so nothing was sent");
        return;
    }
    var action = form._attrs.action;
    var url = (action === undefined || action === "") ? curUrl : resolveUrl(baseUrl(), action);
    url = url.replace(/#.*$/, "").replace(/\?.*$/, "");
    var q = formFields(form, submitter).map(function (p) { return encq(p[0]) + "=" + encq(p[1]); }).join("&");
    N.navigate(url + (q ? "?" + q : ""));
}
function submitViaButton(form, submitter) {
    var ev = new Event("submit", { bubbles: true, cancelable: true });
    ev.submitter = submitter;
    if (dispatch(form, ev)) doSubmit(form, submitter);
}
EP.submit = function () { doSubmit(this, null); };

function activateClick(el, x, y) {
    var init = { bubbles: true, cancelable: true, clientX: x, clientY: y, button: 0, buttons: 1 };
    dispatch(el, makeMouse("mousedown", init));
    dispatch(el, makeMouse("mouseup", init));
    var type = el.localName === "input" ? (el._attrs.type || "text").toLowerCase() : "";
    var prev = null, prevRadio = null;
    if (type === "checkbox") { prev = el.checked; el.checked = !prev; }
    else if (type === "radio") { prev = el.checked; prevRadio = radioGroupChecked(el); setRadio(el); }
    var ok = dispatch(el, makeMouse("click", init));
    if (!ok) {
        if (type === "checkbox") el.checked = prev;
        else if (type === "radio") { el.checked = prev; if (prevRadio && prevRadio !== el) prevRadio.checked = true; }
        return true; // the page cancelled the click
    }
    if (type === "checkbox" || (type === "radio" && !prev)) {
        dispatch(el, new Event("input", { bubbles: true }));
        dispatch(el, new Event("change", { bubbles: true }));
    }
    var n = el.localName;
    if (n !== "input" && n !== "select" && n !== "textarea" && n !== "button") {
        var label = closestTag(el, "label");
        if (label) {
            var control = label._attrs["for"] ? byIdAttr(doc, label._attrs["for"]) : null;
            if (!control) walk(label, function (c) {
                if (c.localName === "input" || c.localName === "select" || c.localName === "textarea" || c.localName === "button") { control = c; return false; }
            });
            if (control && !control.contains(el)) { activateClick(control, x, y); return false; }
        }
    }
    var a = closestTag(el, "a");
    if (a && a._attrs.href !== undefined) {
        var href = a._attrs.href.trim();
        if (/^javascript:/i.test(href)) {
            try { (new Function(href.replace(/^javascript:/i, "")))(); } catch (e) { report(e, "javascript: link"); }
            return true;
        }
        return false; // an ordinary link: the browser follows it
    }
    var btn = closestTag(el, "button"), form = null, submitter = null;
    if (btn) {
        if ((btn._attrs.type || "submit").toLowerCase() === "submit") { form = closestTag(btn, "form"); submitter = btn; }
    } else if (type === "submit" || type === "image") {
        form = closestTag(el, "form"); submitter = el;
    }
    if (form) { submitViaButton(form, submitter); return true; }
    return false;
}
EP.click = function () { activateClick(this, 0, 0); };

/* ---------------------------------------------------------------- document */
Document.prototype.createElement = function (n) { return new Element(String(n).toLowerCase()); };
Document.prototype.createElementNS = function (ns, n) { return new Element(String(n).replace(/^.*:/, "").toLowerCase()); };
Document.prototype.createTextNode = function (t) { return new Text(t); };
Document.prototype.createComment = function (t) { return new Comment(t); };
Document.prototype.createDocumentFragment = function () { return new DocumentFragment(); };
Document.prototype.createEvent = function () {
    var e = new CustomEvent("");
    e.initEvent = function (t, b, c) { this.type = String(t); this.bubbles = !!b; this.cancelable = !!c; };
    e.initCustomEvent = function (t, b, c, d) { this.initEvent(t, b, c); this.detail = d; };
    return e;
};
Document.prototype.getElementById = function (id) { return byIdAttr(this, String(id)); };
Document.prototype.hasFocus = function () { return true; };
Document.prototype.write = function () { unsupported("document.write (ignored)"); };
Document.prototype.writeln = Document.prototype.write;
Object.defineProperties(Document.prototype, {
    body: { get: function () { return childTag(this.documentElement, "body"); } },
    head: { get: function () { return childTag(this.documentElement, "head"); } },
    title: {
        get: function () { var t = findFirst(this, "title"); return t ? textOf(t).trim() : ""; },
        set: function (v) {
            var t = findFirst(this, "title");
            if (!t) { t = new Element("title"); var h = this.head; if (h) h.appendChild(t); }
            t.textContent = String(v);
        }
    },
    currentScript: { get: function () { return this._cur; } },
    activeElement: { get: function () { return this._focus || this.body; } },
    URL: { get: function () { return curUrl; } },
    documentURI: { get: function () { return curUrl; } },
    referrer: { get: function () { return ""; } },
    compatMode: { get: function () { return "CSS1Compat"; } },
    defaultView: { get: function () { return global; } },
    cookie: {
        get: function () { unsupported("document.cookie (cookies are not supported yet; reads as empty)"); return ""; },
        set: function () { unsupported("document.cookie (cookies are not supported yet; writes are ignored)"); }
    },
    location: { get: function () { return locationObj; } }
});

/* ---------------------------------------------------------------- window, location, navigator, timers */
var locationObj = {};
function loc() { return parseUrl(curUrl) || { protocol: "", host: "", pathname: "", search: "", hash: "" }; }
function go(v) { N.navigate(resolveUrl(curUrl, String(v))); }
Object.defineProperties(locationObj, {
    href: { enumerable: true, get: function () { return curUrl; }, set: go },
    protocol: { enumerable: true, get: function () { return loc().protocol; } },
    host: { enumerable: true, get: function () { return loc().host; } },
    hostname: { enumerable: true, get: function () { return loc().host.replace(/:\d+$/, ""); } },
    port: { enumerable: true, get: function () { var m = /:(\d+)$/.exec(loc().host); return m ? m[1] : ""; } },
    pathname: { enumerable: true, get: function () { return loc().pathname; } },
    search: { enumerable: true, get: function () { return loc().search; } },
    origin: { enumerable: true, get: function () { var l = loc(); return l.protocol + "//" + l.host; } },
    hash: {
        enumerable: true, get: function () { return loc().hash; },
        set: function (h) { h = String(h).replace(/^#/, ""); curUrl = curUrl.replace(/#.*$/, "") + (h ? "#" + h : ""); }
    }
});
locationObj.assign = go;
locationObj.replace = go;
locationObj.reload = function () { N.navigate(curUrl); };
locationObj.toString = function () { return curUrl; };

var navigatorObj = {
    userAgent: "Mozilla/5.0 (compatible; XboxBrowser/0.1; Xbox 360)", appName: "Netscape", appVersion: "5.0 (Xbox 360)",
    platform: "Xbox 360", vendor: "", language: "en-US", languages: ["en-US", "en"], onLine: true, cookieEnabled: false,
    hardwareConcurrency: 3, maxTouchPoints: 0, doNotTrack: null, webdriver: false
};
var historyObj = {
    length: 1, state: null,
    back: function () { N.history(-1); }, forward: function () { N.history(1); },
    go: function (n) { N.history(n < 0 ? -1 : (n > 0 ? 1 : 0)); },
    pushState: function (s, t, url) { this.state = s; if (url !== undefined && url !== null) curUrl = resolveUrl(curUrl, String(url)); },
    replaceState: function (s, t, url) { this.state = s; if (url !== undefined && url !== null) curUrl = resolveUrl(curUrl, String(url)); }
};
function makeStorage() {
    var m = new Map();
    return {
        getItem: function (k) { k = String(k); return m.has(k) ? m.get(k) : null; },
        setItem: function (k, v) { m.set(String(k), String(v)); },
        removeItem: function (k) { m.delete(String(k)); },
        clear: function () { m.clear(); },
        key: function (i) { var a = Array.from(m.keys()); return i < a.length ? a[i] : null; },
        get length() { return m.size; }
    };
}
var B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
function btoa(s) {
    s = String(s);
    var o = "", i = 0, a, b, c;
    while (i < s.length) {
        a = s.charCodeAt(i++); b = s.charCodeAt(i++); c = s.charCodeAt(i++);
        if (a > 255 || b > 255 || c > 255) throw new Error("InvalidCharacterError: btoa only accepts Latin-1 text");
        o += B64.charAt(a >> 2) + B64.charAt(((a & 3) << 4) | ((b || 0) >> 4)) +
             (isNaN(b) ? "=" : B64.charAt(((b & 15) << 2) | ((c || 0) >> 6))) + (isNaN(c) ? "=" : B64.charAt(c & 63));
    }
    return o;
}
function atob(s) {
    s = String(s).replace(/[\s=]+/g, "");
    var o = "", bits = 0, acc = 0;
    for (var i = 0; i < s.length; i++) {
        var v = B64.indexOf(s.charAt(i));
        if (v < 0) throw new Error("InvalidCharacterError: atob input is not valid base64");
        acc = ((acc << 6) | v) & 0xffffff; bits += 6;
        if (bits >= 8) { bits -= 8; o += String.fromCharCode((acc >> bits) & 255); }
    }
    return o;
}
function decq(s) { try { return decodeURIComponent(s.replace(/\+/g, " ")); } catch (e) { return s; } }
function URLSearchParams(init) {
    this._l = [];
    var self = this;
    if (typeof init === "string") {
        init = init.replace(/^\?/, "");
        if (init) init.split("&").forEach(function (p) {
            var i = p.indexOf("=");
            self._l.push([decq(i < 0 ? p : p.slice(0, i)), decq(i < 0 ? "" : p.slice(i + 1))]);
        });
    } else if (init && typeof init === "object") {
        Object.keys(init).forEach(function (k) { self._l.push([k, String(init[k])]); });
    }
}
URLSearchParams.prototype.get = function (k) { for (var i = 0; i < this._l.length; i++) if (this._l[i][0] === k) return this._l[i][1]; return null; };
URLSearchParams.prototype.getAll = function (k) { return this._l.filter(function (p) { return p[0] === k; }).map(function (p) { return p[1]; }); };
URLSearchParams.prototype.has = function (k) { return this.get(k) !== null; };
URLSearchParams.prototype.append = function (k, v) { this._l.push([String(k), String(v)]); };
URLSearchParams.prototype.set = function (k, v) { this["delete"](k); this.append(k, v); };
URLSearchParams.prototype["delete"] = function (k) { this._l = this._l.filter(function (p) { return p[0] !== k; }); };
URLSearchParams.prototype.forEach = function (f) { this._l.forEach(function (p) { f(p[1], p[0]); }); };
URLSearchParams.prototype.toString = function () { return this._l.map(function (p) { return encq(p[0]) + "=" + encq(p[1]); }).join("&"); };
function URL(href, base) {
    var full = base !== undefined ? resolveUrl(String(base), String(href)) : String(href);
    var p = parseUrl(full);
    if (!p) throw new TypeError("Invalid URL: " + href);
    this.href = full; this.protocol = p.protocol; this.host = p.host; this.hostname = p.host.replace(/:\d+$/, "");
    this.port = (/:(\d+)$/.exec(p.host) || [0, ""])[1]; this.pathname = p.pathname || "/"; this.search = p.search; this.hash = p.hash;
    this.origin = p.protocol + "//" + p.host; this.searchParams = new URLSearchParams(p.search);
}
URL.prototype.toString = function () { return this.href; };

var timers = Object.create(null), nextTimer = 1, tStart = N.now();
function addTimer(fn, ms, args, repeat) {
    var id = nextTimer++;
    timers[id] = { fn: fn, args: args, repeat: repeat };
    N.timer_set(id, +ms || 0, repeat ? 1 : 0);
    return id;
}
function clearTimer(id) { if (timers[id]) { delete timers[id]; N.timer_clear(id); } }

function installGlobals() {
    global.window = global; global.self = global; global.top = global; global.parent = global; global.frames = global;
    global.document = doc;
    (function () {
        function stub(name) { if (typeof global[name] === "undefined") global[name] = function () { }; }
        stub("NodeList"); stub("HTMLCollection"); stub("HTMLElement"); stub("HTMLScriptElement");
        stub("HTMLInputElement"); stub("HTMLFormElement"); stub("Element"); stub("Node");
        if (typeof global.Image === "undefined")
            global.Image = function () { return doc.createElement("img"); };
        if (typeof global.Intl === "undefined")
            global.Intl = {
                DateTimeFormat: function () { return { format: function (d) { return String(d); },
                    resolvedOptions: function () { return { timeZone: "UTC", locale: "en-US" }; } }; },
                NumberFormat: function () { return { format: function (n) { return String(n); } }; } };
        if (typeof global.customElements === "undefined")
            global.customElements = { define: function () { }, get: function () { return undefined; },
                                      whenDefined: function () { return Promise.resolve(); } };
    })();
    try {
        doc.implementation = {
            createHTMLDocument: function (t) {
                var d = new Document();
                d.readyState = "complete";
                var h = d.createElement("html"), hd = d.createElement("head"), b = d.createElement("body");
                h.appendChild(hd); h.appendChild(b); d.appendChild(h);
                d.documentElement = h;
                return d;
            },
            hasFeature: function () { return true; }
        };
    } catch (e) { }
    Object.defineProperty(global, "location", { configurable: true, get: function () { return locationObj; }, set: go });
    global.navigator = navigatorObj; global.history = historyObj;
    global.localStorage = makeStorage(); global.sessionStorage = makeStorage();
    global.screen = { width: 1280, height: 720, availWidth: 1280, availHeight: 720, colorDepth: 24, pixelDepth: 24 };
    global.innerWidth = 1266; global.innerHeight = 608; global.outerWidth = 1280; global.outerHeight = 720;
    global.devicePixelRatio = 1; global.scrollX = 0; global.scrollY = 0; global.pageXOffset = 0; global.pageYOffset = 0;
    global.performance = { now: function () { return N.now() - tStart; }, timeOrigin: Date.now(), mark: function () {}, measure: function () {} };
    (function () {
        var t0 = Date.now();
        global.performance._timing_disabled = { navigationStart: t0, fetchStart: t0, domainLookupStart: t0, domainLookupEnd: t0,
            connectStart: t0, connectEnd: t0, requestStart: t0, responseStart: t0, responseEnd: t0, domLoading: t0,
            domInteractive: t0, domContentLoadedEventStart: t0, domContentLoadedEventEnd: t0, domComplete: t0,
            loadEventStart: t0, loadEventEnd: t0 };
        global.performance.navigation = { type: 0, redirectCount: 0 };
        global.performance.getEntriesByType = function () { return []; };
        global.performance.getEntriesByName = function () { return []; };
        global.performance.getEntries = function () { return []; };
        if (typeof global.HTMLIFrameElement === "undefined") global.HTMLIFrameElement = function HTMLIFrameElement() {};
        if (typeof global.HTMLCanvasElement === "undefined") global.HTMLCanvasElement = function HTMLCanvasElement() {};
        if (typeof global.HTMLVideoElement === "undefined") global.HTMLVideoElement = function HTMLVideoElement() {};
        if (typeof global.HTMLAudioElement === "undefined") global.HTMLAudioElement = function HTMLAudioElement() {};
    })();
    global.setTimeout = function (fn, ms) { return addTimer(fn, ms, Array.prototype.slice.call(arguments, 2), false); };
    global.setInterval = function (fn, ms) { return addTimer(fn, ms, Array.prototype.slice.call(arguments, 2), true); };
    global.clearTimeout = clearTimer; global.clearInterval = clearTimer;
    global.requestAnimationFrame = function (cb) { return addTimer(function () { cb(N.now() - tStart); }, 16, [], false); };
    global.cancelAnimationFrame = clearTimer;
    global.queueMicrotask = function (f) { Promise.resolve().then(f); };
    global.atob = atob; global.btoa = btoa; global.URL = URL; global.URLSearchParams = URLSearchParams;
    global.addEventListener = function (t, f, o) { addListener(winNode, t, f, o); };
    global.removeEventListener = function (t, f, o) { removeListener(winNode, t, f, o); };
    global.dispatchEvent = function (ev) { return dispatch(winNode, ev); };
    defineHandlers(global, winNode);
    global.getComputedStyle = function (el) { unsupported("getComputedStyle (only inline styles are visible)"); return el.style; };
    global.matchMedia = function (q) {
        unsupported("matchMedia (always reports no match)");
        return { matches: false, media: String(q), addListener: function () {}, removeListener: function () {}, addEventListener: function () {}, removeEventListener: function () {} };
    };
    global.scrollTo = global.scrollBy = global.scroll = function () { unsupported("scrolling from script (ignored)"); };
    global.alert = function (m) { unsupported("alert() (there is no dialog; the text goes to the console)"); N.log(1, "alert: " + fmt(m)); };
    global.confirm = function (m) { unsupported("confirm() (no dialog; answers false)"); N.log(1, "confirm: " + fmt(m)); return false; };
    global.prompt = function (m) { unsupported("prompt() (no dialog; answers null)"); N.log(1, "prompt: " + fmt(m)); return null; };
    global.open = function (u) { unsupported("window.open (use location.href instead)"); return null; };
    global.close = global.focus = global.blur = global.print = function () {};
    global.getSelection = function () { return { toString: function () { return ""; }, rangeCount: 0, removeAllRanges: function () {} }; };
    global.fetch = function (url) {
        unsupported("fetch() (network requests from scripts are not supported yet; the promise is rejected)");
        return Promise.reject(new TypeError("fetch is not supported in this browser yet: " + url));
    };
    function XMLHttpRequest() { this.readyState = 0; this.status = 0; this.responseText = ""; this._l = {}; }
    XMLHttpRequest.prototype.open = function () { this.readyState = 1; };
    XMLHttpRequest.prototype.setRequestHeader = function () {};
    XMLHttpRequest.prototype.addEventListener = function (t, f) { this._l[t] = f; };
    XMLHttpRequest.prototype.send = function () {
        var self = this;
        unsupported("XMLHttpRequest (network requests from scripts are not supported yet; the request fails)");
        global.setTimeout(function () {
            self.readyState = 4; self.status = 0;
            var ev = new Event("error");
            if (typeof self.onerror === "function") self.onerror(ev);
            if (self._l.error) self._l.error(ev);
            if (typeof self.onreadystatechange === "function") self.onreadystatechange(ev);
        }, 0);
    };
    global.XMLHttpRequest = XMLHttpRequest;
    ["MutationObserver", "IntersectionObserver", "ResizeObserver"].forEach(function (name) {
        global[name] = function () {
            this.observe = function () { unsupported(name + " (it never reports anything)"); };
            this.unobserve = function () {}; this.disconnect = function () {}; this.takeRecords = function () { return []; };
        };
    });
    global.Event = Event; global.UIEvent = UIEvent; global.MouseEvent = MouseEvent; global.PointerEvent = PointerEvent;
    global.KeyboardEvent = KeyboardEvent; global.CustomEvent = CustomEvent; global.EventTarget = EventTarget;
    global.Node = Node; global.Element = Element; global.HTMLElement = Element; global.Document = Document;
    global.Text = Text; global.Comment = Comment; global.DocumentFragment = DocumentFragment;
}

/* ---------------------------------------------------------------- the entry points the browser calls */
var xb = {};
global.__xb = xb;
xb.load = function (json, url) {
    curUrl = url;
    readyFired = false;
    doc = new Document();
    var tree = JSON.parse(json);
    var html = new Element(tree[1]);
    for (var i = 0; i < tree[2].length; i++) html._attrs[String(tree[2][i][0]).toLowerCase()] = tree[2][i][1];
    html.parentNode = doc;
    doc.childNodes.push(html);
    doc.documentElement = html;
    build(tree[3], html);
    register(html);
    installGlobals();
    scriptsInserted(html);
};
xb.before_script = function (id) { doc._cur = byId[id] || null; };
xb.after_script = function () { doc._cur = null; };
xb.script_event = function (id, ok) { var el = byId[id]; if (el) dispatch(el, new Event(ok ? "load" : "error")); };
xb.ready = function () {
    if (readyFired) return;
    readyFired = true;
    doc.readyState = "interactive";
    dispatch(doc, new Event("readystatechange"));
    dispatch(doc, new Event("DOMContentLoaded", { bubbles: true }));
    doc.readyState = "complete";
    dispatch(doc, new Event("readystatechange"));
    var le = new Event("load");
    le.target = global;
    if (doc.body && doc.body._attrs.onload !== undefined) inlineHandler(doc.body, le, global);
    dispatch(winNode, le);
};
xb.fire = function (id) {
    var t = timers[id];
    if (!t) { N.timer_clear(id); return; }
    if (!t.repeat) delete timers[id];
    try {
        if (typeof t.fn === "function") t.fn.apply(global, t.args);
        else (new Function(String(t.fn)))();
    } catch (e) { report(e, "timer callback"); }
};
xb.take_dirty = function () { var d = dirty; dirty = false; return d; };
xb.serialize = function () {
    var out = ["<!DOCTYPE html>"];
    ser(doc.documentElement, true, out);
    return out.join("");
};
xb.click = function (id, x, y) {
    var el = byId[id];
    if (!el) return false;
    return activateClick(el, x, y);
};
xb.selftest = function () {
    try {
        xb.load(N.parse('<html><head><title>t</title></head><body><div id="a" class="k"><p class="x">hi <b>there</b></p><input id="i" value="v"></div></body></html>', 0), "https://selftest.invalid/dir/page.html");
        var fails = [];
        var t = function (name, cond) { if (!cond) fails.push(name); };
        var a = document.getElementById("a");
        t("getElementById", !!a && a.className === "k");
        t("querySelector", document.querySelector("div#a > p.x b").textContent === "there");
        t("textContent", a.textContent === "hi there");
        var d = document.createElement("span");
        d.textContent = "z";
        a.appendChild(d);
        t("appendChild", a.lastChild === d && a.children.length === 3);
        d.innerHTML = "<i>q</i>";
        t("innerHTML", d.firstChild.localName === "i" && d.innerHTML === "<i>q</i>");
        d.setAttribute("data-k", "1");
        t("attributes", d.getAttribute("data-k") === "1");
        d.style.color = "red";
        t("style", d.getAttribute("style") === "color: red");
        d.classList.add("m");
        t("classList", d.className === "m");
        var got = 0;
        a.addEventListener("click", function () { got++; });
        d.dispatchEvent(new Event("click", { bubbles: true }));
        t("event bubbling", got === 1);
        var l = document.createElement("a");
        l.setAttribute("href", "../x.png");
        t("url resolve", l.href === "https://selftest.invalid/x.png");
        t("serialize", xb.serialize().indexOf("data-xbid") > 0);
        return fails.length ? "FAIL: " + fails.join(", ") : "ok";
    } catch (e) { return "EXCEPTION: " + errText(e); }
};

})(globalThis);
)JSPRELUDE";