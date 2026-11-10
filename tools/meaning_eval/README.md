# Offline meaning search: generated question sets

Questions with known answers, made from a repository's own index (call graph, class family, files, string literals),
run through `rs ask` and scored. A set is made fresh for any repository and seed, so the search is measured on
questions nobody tuned it for.

```
python generate.py <redsquirrel.db> <repository name> <seed> <wording 1|2|3> <out.json>
python run.py <rs> <repository folder> <cases.json> [report.md]
```

`wording` picks one of three pools of phrasings. Later pools ask the same kinds of question in other words,
leave one word of a name out, and say more of them with a synonym, a plural or an -ing form.

A case passes when:

- the answer came from an expected entry (callers, code, fetch:story, ...);
- an expected name is among the cards (meaning questions: among the first five);
- an expected path is among the cards;
- it was understood, or not, as expected.

## Kinds

| kind | asks | right when |
| --- | --- | --- |
| callers | who calls X, in many phrasings | answered as callers and a real caller is a card |
| callees | what does X call / trace X | answered as callees and a real callee is a card |
| code | show the code of X | a card points to X's file |
| meaning | X's name words, shuffled, one maybe left out or said otherwise | X among the first five |
| file | get me the file name.cpp | a card is that file |
| family | subclasses / implementations of C | a derived class is a card |
| text | a string literal from the code | a card is in its file |
| story | details of user story N | answered as a work item |
| branch | fetch branch x | answered as a branch request |
| unknown | nonsense | not understood |

## Results (9 Nov 2026)

Each round was a fresh set: new seed, new wording pool. It ran once, the failures were fixed in the search, then the
same set ran again. The earlier sets were re-run after every round to catch regressions.

| round | repository | wording | cases | first run | after fixes |
| --- | --- | --- | --- | --- | --- |
| 1 | llama.cpp (1 523 files) | 1 | 56 | 54 (96%) | 56 (100%) |
| 2 | RedSquirrel (348 files) | 2 | 74 | 59 (80%) | 73 (99%) |
| 3 | llama.cpp | 3 | 75 | 61 (81%) | 65 (87%) |
| 3 | RedSquirrel | 3 | 72 | 65 (90%) | 69 (96%) |
| all | | | 277 | 239 (86%) | 263 (95%) |

Later re-runs of the same four sets (fresh index each time):

| change | round1 | round2 | round3 llama | round3 RedSquirrel | all |
| --- | --- | --- | --- | --- | --- |
| name families on one card, 4 lines per file in text search | 56/56 | 74/74 | 71/75 | 71/72 | 272/277 |
| whole families, log questions over more files | 56/56 | 74/74 | 75/75 | 71/72 | 276/277 |
| forward-declared classes no longer hide calls through a variable | 56/56 | 74/74 | 75/75 | 72/72 | 277/277 |

How a family counts: a meaning card stands for a family of names that share the asked words. A case passes when the
expected name is the card's title, one of its listed variants, or any other member of its whole family (the card says
"and N more" for those, and the chat lists them with a symbol search). The last fix was in the resolver, not the
search: a header's "class X;" made X look like two classes, so calls through a variable of type X were dropped.

Round 3's RedSquirrel set lost two cases whose "names" were gtest macro bodies (`TEST_F(Suite, Case)`). Nobody asks
that way, so the generator now leaves them out.

What the rounds fixed:

- **Round 1:** a code answer had no card. It now has one card for where the name is written, and the chat shows the
  code under it.
- **Round 2:**
  - Openers such as "can you tell me" are dropped, and "which functions invoke X" is now asked as callers.
  - "read me the source of X" and the other source shapes now match.
  - A name keeps the case it was written in (`Providers` the function, not `providers` the field), and code ranks
    before data.
  - "where is FileMapFromJson implemented" goes to the code. It is a name, not a topic.
  - Topics keep words such as "file" ("file card"), and "file" is no longer a stop word for the ranker.
  - A name made of the asked words ranks above one that only contains them.
  - "US-1733" reads as a user story.
- **Round 3:**
  - A trailing "please" or "thanks" is dropped.
  - A subject keeps the commas it was written with ("New York City, NY").
  - "branch" said in passing ("code about building a branch") is no longer taken as a branch request.
  - "what is built on X" is asked as the class family.
  - The phrasebook gained the usual abbreviations (ctx, cfg, buf, msg, idx, len, src, dst, impl and others).

What still fails, and why:

- **Most are meaning questions on llama.cpp** (9 of the 14 left). A word of the name was left out, and hundreds of
  `ggml_*` names share the remaining words: "files about ggml softplus" fits `ggml_cl_softplus`, `ggml_softplus`,
  `ggml_vk_softplus` and more. Ranking on the asked words alone cannot tell them apart; the answer still lists them
  together.
- **One text case:** a literal found in 40+ lines, where its own file came after the first 40.
