# What "partial parse" was hiding

> Current status: Cairn now defaults to a hybrid parser. The measurements below
> still describe the tree-sitter fallback, which is used without a compile
> database and for MSVC module/IFC commands libclang cannot consume. Compiler
> resolved declarations and calls take precedence when libclang succeeds.

The ImGui pilot reported *28 ok / 68 partial*. That number is one boolean per
file — `tree_sitter.Node.has_error` — and on real C++ almost every file sets it,
because one unknown macro is enough. It could not distinguish a 3,000-line file
that parsed perfectly apart from one `#ifdef` from a file the grammar never read
at all.

`scripts/parse_quality.py` answers what the boolean cannot, and found one real
defect.

## The defect: 100 symbols indexed under names nobody would search for

Without a preprocessor, tree-sitter cannot tell a calling-convention macro or an
unknown type from part of a function's name:

```cpp
static int IMGUI_CDECL ChildWindowComparer(const void* lhs, const void* rhs)
VkDescriptorSet        ImGui_ImplVulkan_AddTexture(VkSampler s, ...)
GLFWerrorfun           glfwSetErrorCallback(GLFWerrorfun callback)
```

All three were indexed with two-token names: `"IMGUI_CDECL ChildWindowComparer"`,
`"VkDescriptorSet  ImGui_ImplVulkan_AddTexture"`.

**This is worse than dropping the symbol.** A dropped symbol is absent and
retrieval can say so. A misnamed one is present, unfindable by its real name,
and every call to that name silently fails to resolve against it — the symbol
looks indexed while behaving as though it is not.

100 of ImGui's 5,589 symbols (1.8%) were affected. A C++ name is a single
identifier, so whitespace inside one is proof the split went wrong; the trailing
token is taken instead. Operator overloads (`operator ==`) and qualified names
are left exactly as written.

After the fix: **0 malformed names, and 34 additional call edges resolve.** The
symbol count is unchanged, which confirms the diagnosis — nothing was missing,
it was mislabelled.

## What was *not* wrong

The independent cross-check matters more than the fix. Extraction was compared
against a deliberately crude regex scan for function definitions — a bad parser,
but one that is wrong in different places than tree-sitter is.

**It found 2,473 definitions and only 19 that were not extracted (0.8%)**, and
those 19 are inside the six files below. So the 68 "partial" files were, with
those exceptions, being read correctly. The gate is clear: Find References can be
built on this.

## "Partial" is now a proportion, not a bit

The per-file diagnostic now reads, for example:

```
imgui.cpp                 30 unparsed region(s) covering 0.1% of lines
                          (first starts at line 1330 near '"'); symbols may be partial
imstb_truetype.h          1 unparsed region(s) covering 88.0% of lines
                          (first starts at line 504 near '#ifndef'); largely unparsed
imgui_impl_opengl3_loader.h  1 unparsed region(s) covering 100.0% of lines; largely unparsed
```

Across ImGui's 96 files:

| share of lines unparsed | files |
|---|---:|
| largely unparsed (>50%) | 6 |
| substantial (10–50%) | 21 |
| minor (1–10%) | 16 |
| trivial (<1%) | 22 |
| clean | 31 |

The six largely-unparsed files are 7,422 lines, and all six are vendored or
generated: `imstb_truetype.h`, `imstb_rectpack.h`, the generated OpenGL loader,
and three WebGPU examples. On a real repository those are exactly the files
`index.exclude_globs` should be pointed at — and now there is a number that says
which ones.

## Still open

The ambiguous share barely moved (44.6% → 44.5% of call edges). That is a
different problem — overloads and container methods like `resize`, `push_back`,
`ImVec2` — and needs argument counts and signatures to narrow, not better
parsing.
