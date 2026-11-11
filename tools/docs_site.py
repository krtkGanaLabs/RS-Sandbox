#!/usr/bin/env python3
"""Build docs/site/index.html: one self-contained page (inline CSS and JS, no external URLs).

Pages are the Markdown files under docs/ (without images, schemas and the generated per-commit
tables); commits come from docs/changes/commits.json. Usage: docs_site.py [docs folder]
"""
import json, os, sys

DOCS = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "docs"))
SKIP = {"changes/README.md"}   # replaced by the filterable commit table


def collect():
    pages = []
    for root, _, files in os.walk(DOCS):
        for name in files:
            if not name.endswith(".md"):
                continue
            rel = os.path.relpath(os.path.join(root, name), DOCS).replace(os.sep, "/")
            if rel in SKIP or rel.startswith("site/"):
                continue
            text = open(os.path.join(root, name), encoding="utf-8").read()
            title = next((l[2:].strip() for l in text.split("\n") if l.startswith("# ")), rel)
            pages.append({"path": rel, "title": title, "md": text})
    order = ["README.md", "STATUS.md", "phase1/README.md", "decisions/README.md", "changes/releases.md"]
    pages.sort(key=lambda p: (order.index(p["path"]) if p["path"] in order else 99, p["path"]))
    return pages


CSS = """
:root{--bg:#fbfaf8;--fg:#1d1d21;--mut:#6b6b73;--card:#fff;--bd:#e3e1dc;--ac:#c4571f;--code:#f1efea}
@media (prefers-color-scheme:dark){:root{--bg:#0f0f10;--fg:#ececee;--mut:#a9a9b1;--card:#17171a;--bd:#2c2c31;--ac:#e0763a;--code:#1d1d21}}
*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--fg);font:15px/1.55 system-ui,Segoe UI,sans-serif}
#nav{position:fixed;top:0;bottom:0;left:0;width:260px;overflow:auto;padding:16px;border-right:1px solid var(--bd);background:var(--card)}
#nav h1{font-size:16px;margin:0 0 10px}#nav a{display:block;padding:4px 8px;border-radius:6px;color:var(--fg);text-decoration:none;font-size:13px}
#nav a:hover,#nav a.on{background:var(--code);color:var(--ac)}#nav .grp{margin:12px 8px 2px;font-size:11px;text-transform:uppercase;color:var(--mut)}
#main{margin-left:260px;padding:24px 32px;max-width:1100px}
h1,h2,h3{line-height:1.25}a{color:var(--ac)}code{background:var(--code);padding:1px 5px;border-radius:4px;font-size:.9em}
pre{background:var(--code);padding:12px;border-radius:8px;overflow:auto}pre code{padding:0;background:none}
table{border-collapse:collapse;width:100%;margin:12px 0;font-size:13.5px;display:block;overflow:auto}th,td{border:1px solid var(--bd);padding:5px 8px;text-align:left;vertical-align:top}th{background:var(--code)}
blockquote{margin:12px 0;padding:2px 14px;border-left:3px solid var(--bd);color:var(--mut)}
.tools{display:flex;gap:8px;flex-wrap:wrap;margin:12px 0}.tools input,.tools select{padding:6px 8px;border:1px solid var(--bd);border-radius:8px;background:var(--card);color:var(--fg)}
.tools input{flex:1;min-width:180px}.mut{color:var(--mut)}.hash{font-family:ui-monospace,Consolas,monospace}
@media(max-width:760px){#nav{position:static;width:auto;border:0}#main{margin:0;padding:16px}}
"""

JS = r"""
const esc=s=>s.replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;');
function dirname(p){const i=p.lastIndexOf('/');return i<0?'':p.slice(0,i)}
function resolve(base,rel){const parts=(dirname(base)?dirname(base).split('/'):[]);for(const s of rel.split('/')){if(s==='..')parts.pop();else if(s!=='.'&&s!=='')parts.push(s)}return parts.join('/')}
function inline(s,base){
  const codes=[];s=s.replace(/`([^`]+)`/g,(m,c)=>{codes.push(c);return '\u0000'+(codes.length-1)+'\u0000'});
  s=esc(s);
  s=s.replace(/\[([^\]]+)\]\(([^)]+)\)/g,(m,t,u)=>{
    if(/^https?:/.test(u))return t+' <span class="mut">('+u+')</span>';
    const f=u.split('#')[0];const path=resolve(base,f);
    if(f&&PAGES.some(p=>p.path===path))return '<a href="#'+path+'">'+t+'</a>';
    return '<span title="'+esc(path)+'">'+t+'</span>'});
  s=s.replace(/\*\*([^*]+)\*\*/g,'<strong>$1</strong>').replace(/(^|[\s(])\*([^*\s][^*]*)\*/g,'$1<em>$2</em>');
  return s.replace(/\u0000(\d+)\u0000/g,(m,i)=>'<code>'+esc(codes[+i])+'</code>');
}
function md(text,base){
  const L=text.split('\n');let out=[],i=0;
  while(i<L.length){let l=L[i];
    if(l.startsWith('```')){const lang=l.slice(3).trim();let b=[];i++;while(i<L.length&&!L[i].startsWith('```')){b.push(L[i]);i++}i++;
      out.push('<pre><code'+(lang?' class="lang-'+esc(lang)+'"':'')+'>'+esc(b.join('\n'))+'</code></pre>');continue}
    let m=l.match(/^(#{1,6})\s+(.*)$/);if(m){out.push('<h'+m[1].length+'>'+inline(m[2],base)+'</h'+m[1].length+'>');i++;continue}
    if(/^\|/.test(l)&&i+1<L.length&&/^\|[\s:|-]+\|?\s*$/.test(L[i+1])){
      const row=r=>r.replace(/^\||\|\s*$/g,'').split(/(?<!\\)\|/).map(c=>c.trim().replace(/\\\|/g,'|'));
      const h=row(l);i+=2;let rows=[];while(i<L.length&&/^\|/.test(L[i])){rows.push(row(L[i]));i++}
      out.push('<table><thead><tr>'+h.map(c=>'<th>'+inline(c,base)+'</th>').join('')+'</tr></thead><tbody>'+rows.map(r=>'<tr>'+r.map(c=>'<td>'+inline(c,base)+'</td>').join('')+'</tr>').join('')+'</tbody></table>');continue}
    if(/^\s*([-*]|\d+\.)\s+/.test(l)){const ord=/^\s*\d+\./.test(l);let items=[];
      while(i<L.length&&/^\s*([-*]|\d+\.)\s+/.test(L[i])){items.push(L[i].replace(/^\s*([-*]|\d+\.)\s+/,''));i++}
      out.push((ord?'<ol>':'<ul>')+items.map(x=>'<li>'+inline(x,base)+'</li>').join('')+(ord?'</ol>':'</ul>'));continue}
    if(l.startsWith('>')){let b=[];while(i<L.length&&L[i].startsWith('>')){b.push(L[i].replace(/^>\s?/,''));i++}out.push('<blockquote>'+inline(b.join(' '),base)+'</blockquote>');continue}
    if(!l.trim()){i++;continue}
    let p=[];while(i<L.length&&L[i].trim()&&!/^(#{1,6}\s|```|\||>|\s*([-*]|\d+\.)\s)/.test(L[i])){p.push(L[i]);i++}
    if(!p.length){p.push(L[i]);i++}
    out.push('<p>'+inline(p.join(' '),base)+'</p>')}
  return out.join('\n')}
const main=document.getElementById('main'),nav=document.getElementById('nav');
function buildNav(){let h='<h1>RedSquirrel docs</h1><a href="#commits">Commit table</a>';let last='';
  for(const p of PAGES){const g=p.path.includes('/')?p.path.split('/')[0]:'top';if(g!==last){h+='<div class="grp">'+g+'</div>';last=g}
    h+='<a href="#'+p.path+'" data-p="'+p.path+'">'+esc(p.title)+'</a>'}
  nav.innerHTML=h}
function commits(){
  const types=[...new Set(COMMITS.map(c=>c.type))].sort(),scopes=[...new Set(COMMITS.map(c=>c.scope))].sort();
  main.innerHTML='<h1>Commits</h1><p class="mut">'+COMMITS.length+' commits. Search matches hash, subject and why.</p><div class="tools"><input id="q" placeholder="Search"><select id="t"><option value="">All types</option>'+types.map(t=>'<option>'+t+'</option>').join('')+'</select><select id="s"><option value="">All scopes</option>'+scopes.map(t=>'<option>'+t+'</option>').join('')+'</select></div><p id="cnt" class="mut"></p><table><thead><tr><th>Date</th><th>Hash</th><th>Subject</th><th>Why</th></tr></thead><tbody id="rows"></tbody></table>';
  const f=()=>{const q=document.getElementById('q').value.toLowerCase(),t=document.getElementById('t').value,s=document.getElementById('s').value;
    const r=COMMITS.filter(c=>(!t||c.type===t)&&(!s||c.scope===s)&&(!q||(c.hash+' '+c.subject+' '+c.why).toLowerCase().includes(q)));
    document.getElementById('cnt').textContent=r.length+' shown'+(r.length>400?' (first 400)':'');
    document.getElementById('rows').innerHTML=r.slice(0,400).map(c=>'<tr><td>'+c.date+'</td><td class="hash">'+c.hash+'</td><td>'+esc(c.subject)+'</td><td>'+(esc(c.why)||'—')+'</td></tr>').join('')};
  for(const id of['q','t','s'])document.getElementById(id).addEventListener('input',f);f()}
function route(){const h=decodeURIComponent(location.hash.slice(1))||'README.md';
  nav.querySelectorAll('a').forEach(a=>a.classList.toggle('on',a.getAttribute('href')==='#'+h));
  if(h==='commits'){commits();return}
  const p=PAGES.find(x=>x.path===h)||PAGES[0];main.innerHTML=md(p.md,p.path);window.scrollTo(0,0)}
buildNav();addEventListener('hashchange',route);route();
"""


def main():
    pages = collect()
    commits = json.load(open(os.path.join(DOCS, "changes", "commits.json"), encoding="utf-8"))
    data = lambda o: json.dumps(o, ensure_ascii=False).replace("</", "<\\/")
    html = ("<!doctype html><html lang=\"en\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
            "<title>RedSquirrel docs</title><style>%s</style></head><body><nav id=\"nav\"></nav><main id=\"main\"></main>"
            "<script>const PAGES=%s;const COMMITS=%s;%s</script></body></html>") % (CSS, data(pages), data(commits), JS)
    out = os.path.join(DOCS, "site")
    os.makedirs(out, exist_ok=True)
    open(os.path.join(out, "index.html"), "w", encoding="utf-8").write(html)
    print("site: %d pages, %d commits, %d bytes" % (len(pages), len(commits), len(html)))


main()
