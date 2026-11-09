# Study: the Atlas written by three models, as text and as rs-html

> [!NOTE] What this is
> A study run, not a feature test of the HTTP path. The same Atlas request RedSquirrel sends was given to three
> Claude models (Haiku, Sonnet and Opus) for three repositories (RedSquirrel, llama.cpp and GEAR). Each answered twice:
> the Atlas texts (the app's own format) and one overview page in **rs-html v1**. Every answer then went through
> RedSquirrel's own code: the Atlas writer stored the texts, the rs-html check cleaned the pages, and `import_page`
> put both into the repository as team pages, one group per model (`krka_haiku`, `krka_sonnet`, `krka_opus`).

## How it was run

1. **The request.** Built from each repository's index with `AtlasRepositorySlots` and `AtlasWriterRequest`, exactly
   as the app builds it ([samples](samples/)). The system text is the same for every call.
2. **The models.** Nine runs at once, one per model and repository, each a separate helper agent given only the
   request, the system text and the rs-html rules. Started 2026-11-09T21:02:14 UTC.
3. **The app's own path.** Each text answer was handed to `WriteAtlasSlots` through a completer that returns the
   recorded reply, so slots, length cuts, fingerprints and the saved file were made by the real code. Each page went
   through `CleanHtml`.
4. **The injection.** `rs import_page file=... place=team group=krka_<model>`, the same command an agent uses through
   `rs mcp`. 18 pages, 5 to 8 ms each.
5. **The look.** Every page drawn by the app (Linux screenshot harness) and set side by side below.

> [!WARNING] What this does not test
> The HTTP path: the API key from the Windows Credential Manager, the company proxy, streaming and error codes. Those
> need one live call with a key on Windows. The token counts below are estimates (about 3.8 characters per token) of
> what the app's own call would cost; the helper agents themselves used 705,073 tokens in all, most of it their own
> instructions, which the app does not send.

## Results

| Repository | Model | Places | Words | Over the limit | Cards | Code names | Page links | Pictures | Input ≈ tokens | Output ≈ tokens | Time (s) |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| RedSquirrel | Haiku | 15 | 256 | 1 | 15 | 39 | 3 | 0 | 2,454 | 1,824 | 48.0 |
| RedSquirrel | Sonnet | 15 | 260 | 0 | 15 | 6 | 6 | 0 | 2,454 | 1,804 | 38.5 |
| RedSquirrel | Opus | 15 | 337 | 0 | 15 | 39 | 4 | 0 | 2,454 | 2,403 | 73.2 |
| llama.cpp | Haiku | 15 | 263 | 0 | 14 | 16 | 0 | 0 | 1,964 | 1,399 | 48.7 |
| llama.cpp | Sonnet | 15 | 285 | 0 | 15 | 19 | 2 | 0 | 1,964 | 1,590 | 29.8 |
| llama.cpp | Opus | 15 | 296 | 0 | 15 | 20 | 5 | 0 | 1,964 | 2,031 | 48.1 |
| GEAR | Haiku | 12 | 231 | 0 | 12 | 4 | 0 | 1 | 1,515 | 1,245 | 31.3 |
| GEAR | Sonnet | 12 | 210 | 0 | 12 | 13 | 1 | 0 | 1,515 | 1,301 | 22.6 |
| GEAR | Opus | 12 | 236 | 0 | 12 | 11 | 3 | 1 | 1,515 | 1,648 | 43.4 |

**By model, over the three repositories:**

| Model | Average time (s) | Average output ≈ tokens | Average words in the texts | Texts over their limit | Average code names in the page |
| --- | ---: | ---: | ---: | ---: | ---: |
| Haiku | 42.7 | 1,489 | 250 | 1 | 20 |
| Sonnet | 30.3 | 1,565 | 252 | 0 | 13 |
| Opus | 54.9 | 2,027 | 290 | 0 | 23 |

- **Every answer fitted the app.** All 126 places were written; one text (Haiku, RedSquirrel) was longer than its
  place allows and was cut at a word, as the writer does.
- **Every page kept to rs-html v1.** The check took nothing out of any of the nine pages: no scripts, no outside
  addresses, no unknown tags or styles.
- **Pictures came from the facts.** Two GEAR pages used the README's icon (`Assets/Icons/Icon48x48.png`), the only
  picture the facts named.

## How the three differ

- **Haiku** writes short texts with many code names; it was the only one with a text over its limit.
- **Sonnet** was the fastest in all three repositories, kept every text within its limit, and wrote the fewest
  code names in its pages.
- **Opus** wrote the most (the longest texts and pages), linked to other Atlas pages most, and took the longest.

For an Atlas written once per repository and kept, all three are cheap: about 1,978 tokens in and
1,694 out per repository, both forms together.

## The pages side by side

Each picture shows Haiku, Sonnet and Opus from left to right.

### RedSquirrel

![RedSquirrel, rs-html pages by model](images/rs_html_by_model.png)

![RedSquirrel, Atlas texts by model](images/rs_md_by_model.png)

### llama.cpp

![llama.cpp, rs-html pages by model](images/llama_html_by_model.png)

![llama.cpp, Atlas texts by model](images/llama_md_by_model.png)

### GEAR

![GEAR, rs-html pages by model](images/gear_html_by_model.png)

![GEAR, Atlas texts by model](images/gear_md_by_model.png)

### The groups on the Atlas home

![GEAR's Atlas home with the three model groups](images/gear_team_groups.png)

## rs-html in RedSquirrel

- **Placement.** An rs-html page is a set of cards on the Atlas grid of 12 columns: `wide` takes the row, `half` 6
  columns, `small` 4. Cards in a row line up at the top; content never spills into the next card. Headers, the side
  bar and menus are never HTML.
- **Only the schema's extras.** `rs-card`, `rs-link` (an Atlas page), `rs-code` (a code page) and `rs-img` (a picture
  from the repository) are the only capabilities beyond plain structure. Everything else is removed before drawing,
  and the page says what was taken out.
- **Drawn natively.** rs-html becomes the same blocks as Markdown, so it needs no HTML engine, works inside APACE, and
  follows the theme. The Drey viewer (litehtml) is for other HTML, such as exported reports and generated
  documentation, once it is merged.
- **Where it shows:** Atlas note and team pages, `.html` files in the code reader (through the same schema), and the
  same pages in Memory's notes. Prompt, header and footer cards stay plain text, because they go to models.

## Files

- [samples/](samples/): the system text, the three requests, every answer and every page, and the rs-html rules.
- The team pages are in each repository's `.redsquirrel/atlas/krka_<model>/`.
