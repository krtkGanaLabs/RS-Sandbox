#!/usr/bin/env python3
"""Tests of guidelines_draft.py:  python3 tools/test_guidelines_draft.py"""
import json
import pathlib
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import guidelines_draft  # noqa: E402

PAGE = """﻿---
title: not a heading
- Use this front matter bullet? No.
---
# Example style guide

## 3.1 Naming

- Use descriptive names.
  - Never shorten a unit, write speedMmPerS.
- Classes are nouns.

````markdown
```
- Use nothing inside a four-backtick fence.
```
- Still inside.
````

~~~
- Use nothing inside a tilde fence.
~~~

## 3.2 Threading

1. A thread must be joined before its owner goes away.
"""


class DraftTests(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.page = pathlib.Path(self.folder.name) / "style.md"
        self.page.write_bytes(PAGE.encode("utf-8") + b"\n- Avoid \xff bad bytes.\n")

    def tearDown(self):
        self.folder.cleanup()

    def test_cards_skip_front_matter_and_fences_and_never_invent_checks(self):
        result = guidelines_draft.draft([str(self.page)], None, None, "G")
        texts = [card["text"] for card in result["guidelines"]]
        self.assertEqual(result["rules"], [])
        self.assertTrue(all(card["checks"] == [] and card["checkable"] is False for card in result["guidelines"]))
        self.assertFalse(any("front matter" in text or "inside" in text for text in texts))
        self.assertEqual(result["guidelines"][0]["source"], {"doc": "Example style guide", "section": "3.1"})
        nested = [card for card in result["guidelines"] if card["title"].startswith("Never shorten")]
        self.assertEqual(len(nested), 1)
        self.assertIn("Under: Use descriptive names.", nested[0]["text"])
        self.assertTrue(any(card["id"] == "G-THR-01" for card in result["guidelines"]))
        self.assertTrue(any("bad bytes" in text for text in texts))   # replaced, not a crash

    def test_the_command_line_checks_the_prefix_and_counts_cards(self):
        script = str(pathlib.Path(guidelines_draft.__file__))
        bad = subprocess.run([sys.executable, "-I", script, str(self.page), "--prefix", "G-1"], capture_output=True, text=True)
        self.assertNotEqual(bad.returncode, 0)
        out = pathlib.Path(self.folder.name) / "draft.json"
        good = subprocess.run([sys.executable, "-I", script, str(self.page), "--out", str(out)], capture_output=True, text=True)
        self.assertEqual(good.returncode, 0, good.stderr)
        cards = json.loads(out.read_text(encoding="utf-8"))["guidelines"]
        self.assertIn("%d guideline cards" % len(cards), good.stderr)


if __name__ == "__main__":
    unittest.main()
