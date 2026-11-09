# rs-html v1: the HTML a model may write for RedSquirrel's Atlas

A page is a fragment (no <html>, <head>, <body>). Anything not listed here is removed before drawing.

Tags: div, section, p, h2, h3, h4, ul, ol, li, table, thead, tbody, tr, th, td, b, strong, i, em, code, pre,
span, br, hr, blockquote, small, mark.

Attributes: class and style only.
- class, from this set: grid (a row of cards that wraps), card, wide, half, small, muted, accent, ok, warn, bad, pill.
- style, only these properties: color, background, font-weight, font-style, border, border-left, border-radius,
  padding, margin, text-align, width (in %). No url(...).

RedSquirrel elements (the only extra capabilities):
- <rs-card size="wide|half|small" title="Heading"> ... </rs-card>  a card on the Atlas grid (12 columns: 12, 6, 4)
- <rs-link page="overview:|file:path|note:id|team:id">words</rs-link>  opens that Atlas page
- <rs-code name="Qualified::Name">words</rs-code>  opens that code page
- <rs-img src="repo/relative/path.png" alt="what it shows">  a picture from the repository

Never: script, style or link tags, on* attributes, href or src to anything else, iframes, forms.
Colours: prefer the classes; a style colour is a theme hint, the app may change it for light and dark.
