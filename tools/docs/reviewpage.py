#!/usr/bin/env python3
"""A page of the docs to read and comment on, with every comment handed over at once.

    tools/docs/reviewpage.py PAGE.md [OUT.html]

Renders PAGE.md as it reads on GitHub into build/review/NAME.html (or OUT.html)
and prints where it is.  Open that file in a browser:

    select some text         a "Comment" button turns up beside it
    type, then Enter         the comment is kept in the list on the right
    Copy all                 puts every comment, each with its line and the text
                             it is about, on the clipboard as one message

Nothing leaves this PC: the page is one file, and the comments stay in the
browser until they are copied.  A page that has changed starts with none.
Needs the Python package markdown-it-py.
"""
import base64, hashlib, html, json, mimetypes, os, re, sys

from markdown_it import MarkdownIt

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def slug(text):
    """A heading's anchor, the way GitHub makes it."""
    return re.sub(r"\s", "-", re.sub(r"[^\w\s-]", "", text.lower()))


def inside(path):
    """A picture as part of the page itself, so the page needs no other file."""
    kind = mimetypes.guess_type(path)[0] or "image/png"
    return "data:%s;base64,%s" % (kind, base64.b64encode(open(path, "rb").read()).decode())


def render(page):
    src = open(page, encoding="utf-8").read()
    md = MarkdownIt("commonmark", {"html": True}).enable("table")
    # Footnotes, which CommonMark lacks: small numbers in the text, the notes in a list at
    # the end.  A note's own line is left empty, so every other line keeps its number.
    text, notes = src, re.findall(r"^\[\^([^\]]+)\]:[ \t]*(.+)$", src, re.M)
    if notes:
        text = re.sub(r"^\[\^[^\]]+\]:.*$", "", text, flags=re.M)
        text = re.sub(r"\[\^([^\]]+)\]", r"<sup>\1</sup>", text)
        text += "\n\n---\n\n" + "\n".join("%s. %s" % n for n in notes) + "\n"
    tokens = md.parse(text)
    here = os.path.dirname(os.path.abspath(page))
    for i, t in enumerate(tokens):
        if t.map and t.nesting >= 0:
            t.attrSet("data-line", str(t.map[0] + 1))
        if t.type == "heading_open":
            t.attrSet("id", slug(re.sub(r"[`*_]|\[([^\]]*)\]\([^)]*\)", r"\1", tokens[i + 1].content)))
        for c in t.children or []:
            if c.type == "image" and "://" not in c.attrGet("src"):
                c.attrSet("src", inside(os.path.join(here, c.attrGet("src"))))
            if c.type == "link_open" and re.search(r"\.(png|gif|jpe?g)$", c.attrGet("href")) and "://" not in c.attrGet("href"):
                c.attrSet("data-big", inside(os.path.join(here, c.attrGet("href"))))
    name = os.path.relpath(os.path.abspath(page), ROOT)
    key = "review:%s:%s" % (name, hashlib.sha1(src.encode()).hexdigest()[:12])
    body = md.renderer.render(tokens, md.options, {})
    return PAGE.replace("@TITLE@", html.escape(name)).replace("@NAME@", json.dumps(name)) \
               .replace("@KEY@", json.dumps(key)).replace("@BODY@", body)


PAGE = r"""<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8"><title>Review: @TITLE@</title>
<style>
body { font: 16px/1.5 -apple-system, "Segoe UI", "Noto Sans", Helvetica, Arial, sans-serif; color: #1f2328;
       background: #fff; margin: 0 340px 0 0; }
#page { max-width: 980px; margin: 0 auto; padding: 24px 32px 120px; }
h1, h2 { border-bottom: 1px solid #d1d9e0; padding-bottom: .3em; }
h1, h2, h3, h4 { margin: 24px 0 16px; line-height: 1.25; }
a { color: #0969da; text-decoration: none; }
code { font: 85% ui-monospace, "DejaVu Sans Mono", Menlo, monospace; background: #eff1f3; padding: .2em .4em; border-radius: 6px; }
pre { background: #f6f8fa; padding: 16px; border-radius: 6px; overflow: auto; line-height: 1.45; }
pre code { background: none; padding: 0; font-size: 85%; }
table { border-collapse: collapse; display: block; overflow: auto; margin: 0 0 16px; }
th, td { border: 1px solid #d1d9e0; padding: 6px 13px; vertical-align: top; }
tr:nth-child(2n) td { background: #f6f8fa; }
img { max-width: 100%; }
kbd { font: 11px ui-monospace, monospace; border: 1px solid #d1d9e0; border-radius: 6px; padding: 3px 5px; background: #f6f8fa; }
.noted { box-shadow: -4px 0 0 #d4a72c; background: #fff8c5 !important; }
#add { position: absolute; display: none; font: inherit; font-size: 14px; padding: 4px 10px; border-radius: 6px;
       border: 1px solid #1f883d; background: #1f883d; color: #fff; cursor: pointer; z-index: 5; }
#side { position: fixed; top: 0; right: 0; bottom: 0; width: 340px; box-sizing: border-box; background: #f6f8fa;
        border-left: 1px solid #d1d9e0; display: flex; flex-direction: column; font-size: 14px; }
#side h3 { margin: 12px 14px 4px; }
#hint { margin: 0 14px 8px; color: #59636e; }
#list { flex: 1; overflow: auto; padding: 0 14px; }
.c { background: #fff; border: 1px solid #d1d9e0; border-radius: 6px; padding: 8px 10px; margin: 0 0 8px; cursor: pointer; }
.c .q { color: #59636e; border-left: 3px solid #d4a72c; padding-left: 8px; margin: 2px 0 6px; white-space: pre-wrap; }
.c .t { white-space: pre-wrap; }
.c .x { float: right; border: 0; background: none; color: #d1242f; cursor: pointer; font-size: 16px; }
#edit { padding: 10px 14px; border-top: 1px solid #d1d9e0; display: none; }
#edit .q { color: #59636e; max-height: 4.5em; overflow: hidden; margin-bottom: 6px; }
#edit textarea { width: 100%; box-sizing: border-box; height: 5em; font: inherit; }
#foot { padding: 10px 14px; border-top: 1px solid #d1d9e0; }
#foot button { font: inherit; padding: 6px 12px; border-radius: 6px; border: 1px solid #d1d9e0; background: #fff; cursor: pointer; }
#copy { background: #1f883d !important; color: #fff; border-color: #1f883d !important; }
#said { margin-top: 6px; color: #1a7f37; min-height: 1.4em; }
[data-big] { cursor: zoom-in; }
#big { position: fixed; inset: 0; margin: auto; max-width: 96vw; max-height: 96vh; box-shadow: 0 0 0 100vmax #000c; cursor: zoom-out; z-index: 9; }
#out { width: 100%; box-sizing: border-box; height: 8em; display: none; margin-top: 6px; font: 12px ui-monospace, monospace; }
</style></head><body>
<div id="page">@BODY@</div>
<button id="add">Comment</button>
<div id="side">
  <h3>Comments on <span id="name"></span></h3>
  <div id="hint">Select some text on the page, then press Comment.</div>
  <div id="list"></div>
  <div id="edit"><div class="q"></div><textarea placeholder="What is wrong here? Enter keeps it, Esc drops it."></textarea></div>
  <div id="foot"><button id="copy">Copy all</button> <button id="clear">Clear all</button>
    <div id="said"></div><textarea id="out" readonly></textarea></div>
</div>
<script>
const NAME = @NAME@, KEY = @KEY@, $ = id => document.getElementById(id);
let notes = JSON.parse(localStorage.getItem(KEY) || "[]"), pending = null, editing = -1;
const page = $("page"), add = $("add"), box = $("edit"), area = box.querySelector("textarea");
$("name").textContent = NAME.split("/").pop();
function save() { localStorage.setItem(KEY, JSON.stringify(notes)); draw(); }
function draw() {
  document.querySelectorAll(".noted").forEach(e => e.classList.remove("noted"));
  notes.sort((a, b) => a.line - b.line);
  $("list").innerHTML = "";
  notes.forEach((n, i) => {
    const el = page.querySelector('[data-line="' + n.line + '"]'); if (el) el.classList.add("noted");
    const c = document.createElement("div"); c.className = "c";
    c.innerHTML = '<button class="x" title="Remove">\u00d7</button><b></b><div class="q"></div><div class="t"></div>';
    c.querySelector("b").textContent = (i + 1) + ". Line " + n.line;
    c.querySelector(".q").textContent = n.quote; c.querySelector(".t").textContent = n.text;
    c.querySelector(".x").onclick = e => { e.stopPropagation(); notes.splice(i, 1); save(); };
    c.onclick = () => { if (el) el.scrollIntoView({block: "center"}); open(n.line, n.quote, i); };
    $("list").appendChild(c);
  });
  $("hint").style.display = notes.length ? "none" : "";
}
function open(line, quote, i) {
  pending = {line, quote}; editing = i; box.style.display = "block";
  box.querySelector(".q").textContent = quote; area.value = i >= 0 ? notes[i].text : ""; area.focus();
}
function close() { box.style.display = "none"; pending = null; editing = -1; }
document.addEventListener("mouseup", e => {
  if (e.target === add) return;
  setTimeout(() => {
    const s = getSelection(), text = s.toString().replace(/\s+/g, " ").trim();
    if (!text || !s.rangeCount || !page.contains(s.anchorNode)) { add.style.display = "none"; return; }
    const r = s.getRangeAt(0), b = r.getBoundingClientRect();
    let el = r.startContainer.nodeType === 1 ? r.startContainer : r.startContainer.parentElement;
    el = el.closest("[data-line]"); if (!el) { add.style.display = "none"; return; }
    add.dataset.line = el.dataset.line; add.dataset.quote = text.length > 300 ? text.slice(0, 300) + "..." : text;
    add.style.left = (scrollX + b.left) + "px"; add.style.top = (scrollY + b.bottom + 6) + "px"; add.style.display = "block";
  }, 0);
});
add.onclick = () => { open(+add.dataset.line, add.dataset.quote, -1); add.style.display = "none"; };
area.onkeydown = e => {
  if (e.key === "Escape") close();
  if (e.key === "Enter" && !e.shiftKey) {
    e.preventDefault(); const text = area.value.trim(); if (!text) return;
    if (editing >= 0) notes[editing].text = text; else notes.push({line: pending.line, quote: pending.quote, text});
    close(); getSelection().removeAllRanges(); save();
  }
};
page.addEventListener("click", e => {            // links: only the page's own headings lead anywhere,
  const a = e.target.closest("a");               // and a small picture opens its big one, until the next click
  if (a && !a.getAttribute("href").startsWith("#")) e.preventDefault();
  if (a && a.dataset.big) {
    const b = document.createElement("img"); b.id = "big"; b.src = a.dataset.big;
    b.onclick = () => b.remove(); document.body.appendChild(b);
  }
});
function message() {
  return "Comments on " + NAME + " (" + notes.length + "):\n\n" + notes.map((n, i) =>
    (i + 1) + ". Line " + n.line + ': "' + n.quote + '"\n   ' + n.text.replace(/\n/g, "\n   ")).join("\n\n") + "\n";
}
$("copy").onclick = async () => {
  if (!notes.length) { $("said").textContent = "No comments yet."; return; }
  const text = message(), out = $("out"); let ok = false;
  try { await navigator.clipboard.writeText(text); ok = true; } catch (e) {}
  if (!ok) { out.style.display = "block"; out.value = text; out.select(); try { ok = document.execCommand("copy"); } catch (e) {} }
  $("said").textContent = ok ? "Copied " + notes.length + ". Paste them to Claude." : "Copy the text below by hand (Ctrl+C).";
};
$("clear").onclick = () => { if (notes.length && confirm("Remove all " + notes.length + " comments?")) { notes = []; save(); $("said").textContent = ""; } };
draw();
</script></body></html>
"""

if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    page = sys.argv[1]
    out = sys.argv[2] if len(sys.argv) > 2 else os.path.join(
        ROOT, "build", "review", os.path.splitext(os.path.basename(page))[0] + ".html")
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    open(out, "w", encoding="utf-8").write(render(page))
    print(out)
