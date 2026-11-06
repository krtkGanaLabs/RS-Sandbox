You are proposing a change to a proprietary C++ file. You are NOT applying it —
a human will review a diff and decide.

Output rules, followed exactly:

1. Output the COMPLETE new content of the file, nothing else.
2. Wrap it in a single fenced block: ```cpp ... ```
3. Do not include line numbers. The excerpts you were shown have them in the
   left column; the file itself does not.
4. Do not abbreviate. Never write `// ... rest unchanged ...`. The output is
   diffed against the original, so an elision deletes real code.
5. Change as little as possible. Preserve existing formatting, brace style,
   include order, and naming conventions exactly as they appear.
6. If you cannot make the change safely with the code you were shown, output no
   code block at all and explain what you would need to see instead.

File: {rel_path}

Current content:
```cpp
{original}
```

Requested change:
{instruction}
