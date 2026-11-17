"""Reads a demo .rsui: the (shot name, caption) pairs, in order. A caption is the "# caption:" line right before a screenshot step."""
import re


def read_beats(script_path):
    beats = []
    caption = ""
    with open(script_path, encoding="utf-8") as script:
        for line in script:
            text = line.strip()
            match = re.match(r"#\s*caption:\s*(.*)$", text)
            if match:
                caption = match.group(1).strip()
                continue
            match = re.match(r'(?:screenshot|scene)\s+"([^"]+)"', text)
            if match and text.startswith("screenshot"):
                beats.append((match.group(1), caption))
                caption = ""
    return beats


def find_shot(run_folder, name):
    import os
    for folder in (os.path.join(run_folder, "shots"), run_folder):
        path = os.path.join(folder, name + ".png")
        if os.path.isfile(path):
            return path
    return None
