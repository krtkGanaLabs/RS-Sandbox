#!/usr/bin/env python3
"""make_walkthrough.py <run folder> <demo.rsui> <out.html>

One self-contained HTML stepper from a demo run: the shots of <run folder>\\shots (or the folder itself) embedded as data: URIs, with the captions
of the "# caption:" lines of demo.rsui. Previous / Next, the arrow keys and a step list. Dark theme, laptop and phone.
"""
import base64
import html
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from demo_captions import read_beats, find_shot  # noqa: E402

PAGE = """<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>RedSquirrel walkthrough</title>
<style>
:root{--bg:#14171c;--panel:#1d2128;--line:#2c323b;--text:#e6e9ee;--muted:#9aa3b0;--accent:#ff7a3d}
*{box-sizing:border-box}
body{margin:0;background:var(--bg);color:var(--text);font:16px/1.5 system-ui,-apple-system,Segoe UI,Roboto,sans-serif}
.wrap{max-width:1280px;margin:0 auto;padding:16px;display:grid;grid-template-columns:240px 1fr;gap:16px}
h1{font-size:18px;margin:0 0 4px}
.sub{color:var(--muted);font-size:14px;margin:0 0 12px}
nav{background:var(--panel);border:1px solid var(--line);border-radius:10px;padding:8px;max-height:calc(100vh - 32px);overflow:auto;position:sticky;top:16px;align-self:start}
nav button{display:block;width:100%;text-align:left;background:none;border:0;color:var(--muted);padding:8px 10px;border-radius:6px;font:inherit;font-size:14px;cursor:pointer}
nav button:hover{background:var(--line)}
nav button.on{background:var(--accent);color:#1a1209;font-weight:600}
main{min-width:0}
figure{margin:0;background:var(--panel);border:1px solid var(--line);border-radius:10px;overflow:hidden}
figure img{display:block;width:100%;height:auto;background:#000}
figcaption{padding:14px 16px;font-size:17px}
.step{color:var(--accent);font-size:13px;font-weight:600;letter-spacing:.04em;text-transform:uppercase}
.bar{display:flex;gap:8px;margin-top:12px}
.bar button{flex:1;background:var(--panel);color:var(--text);border:1px solid var(--line);border-radius:8px;padding:12px;font:inherit;cursor:pointer}
.bar button:hover:not(:disabled){border-color:var(--accent)}
.bar button:disabled{opacity:.35;cursor:default}
@media(max-width:800px){.wrap{grid-template-columns:1fr;padding:16px}nav{position:static;max-height:none;order:2;display:flex;flex-wrap:wrap;gap:4px}nav button{width:auto}figcaption{font-size:16px}}
</style></head><body>
<div class="wrap">
<nav id="list" aria-label="Steps"></nav>
<main>
<h1>RedSquirrel walkthrough</h1>
<p class="sub">Use the arrow keys or the buttons.</p>
<figure><img id="shot" alt=""><figcaption><div class="step" id="step"></div><div id="caption"></div></figcaption></figure>
<div class="bar"><button id="prev">Previous</button><button id="next">Next</button></div>
</main></div>
<script>
const beats = __BEATS__;
let at = 0;
const list = document.getElementById("list");
beats.forEach((beat, index) => {
  const button = document.createElement("button");
  button.textContent = beat.name;
  button.onclick = () => show(index);
  list.appendChild(button);
});
function show(index) {
  at = Math.max(0, Math.min(beats.length - 1, index));
  const beat = beats[at];
  document.getElementById("shot").src = beat.image;
  document.getElementById("shot").alt = beat.caption;
  document.getElementById("step").textContent = "Step " + (at + 1) + " of " + beats.length + " - " + beat.name;
  document.getElementById("caption").textContent = beat.caption;
  document.getElementById("prev").disabled = at === 0;
  document.getElementById("next").disabled = at === beats.length - 1;
  [...list.children].forEach((child, i) => child.classList.toggle("on", i === at));
  list.children[at].scrollIntoView({block: "nearest"});
}
document.getElementById("prev").onclick = () => show(at - 1);
document.getElementById("next").onclick = () => show(at + 1);
document.addEventListener("keydown", (event) => {
  if (event.key === "ArrowRight" || event.key === "ArrowDown") show(at + 1);
  if (event.key === "ArrowLeft" || event.key === "ArrowUp") show(at - 1);
});
show(0);
</script></body></html>
"""


def main(argv):
    if len(argv) != 4:
        print(__doc__)
        return 2
    run_folder, script_path, out_path = argv[1:]
    import json
    beats = []
    for name, caption in read_beats(script_path):
        path = find_shot(run_folder, name)
        if path is None:
            print("no shot for %s, skipped" % name)
            continue
        with open(path, "rb") as image:
            data = base64.b64encode(image.read()).decode("ascii")
        beats.append({"name": name, "caption": caption, "image": "data:image/png;base64," + data})
    if not beats:
        print("no shots found in " + run_folder)
        return 1
    payload = json.dumps(beats).replace("</", "<\\/")
    with open(out_path, "w", encoding="utf-8") as out:
        out.write(PAGE.replace("__BEATS__", payload))
    print("wrote %s (%d steps)" % (out_path, len(beats)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
