#!/usr/bin/env python3
"""Copies the engine's source from seque (its folder as the argument, ../seque unless said) into engine/moono,
without its dated working notes. Only comments change: the build is the same either way."""
import pathlib, re, sys
here = pathlib.Path(__file__).resolve().parent
seque = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else here.parent.parent / "seque") / "moono"
FILES = ["src/plugin.c", "src/plugin_api_v1.h"] + ["dsp/" + f for f in
    "dfam.c dfam.h west_osc.h moono_cc.c moono_cc.h moono_delay.c moono_delay.h moono_dsp.c moono_dsp.h moono_spring.c moono_spring.h params.h".split()]
NOTE = re.compile(r"[ \t]*\([^()\\]*\buser 20\d\d-\d\d-\d\d[^()\\]*\)([,;:.]*)", re.I)
MARK = re.compile(r"[,;:.]?[ \t]*\buser 20\d\d-\d\d-\d\d\b", re.I)
def clean(text):
    text = NOTE.sub(lambda m: m[0] if "*/" in m[0] else m[1] + ("\n * " if "\n" in m[0] else ""), text)
    text = MARK.sub("", text)
    text = re.sub(r"\(, (?=by ear)", "(", text)
    text = re.sub(r"(\n[ \t]*\*)[ \t]*([,;:.]+)[ \t]+(?=\S)", r"\2\1 ", text)      # punctuation left at a line's start
    text = re.sub(r"\n[ \t]*\*[ \t]+\*/", " */", text)
    text = re.sub(r"[ \t]*/\*[ \t]*\*/", "", text)
    return re.sub(r"[ \t]+$", "", text, flags=re.M)
# comments seque keeps for itself go, whole: those matching its private list (moono/tools/public_scrub.txt, one pattern a line)
_list = seque / "tools" / "public_scrub.txt"
SOURCES = re.compile("|".join(l.strip() for l in _list.read_text().splitlines() if l.strip() and not l.startswith("#")), re.I) if _list.exists() else None
def scrub(text):
    if not SOURCES: return text
    text = re.sub(r"[ \t]*/\*.*?\*/", lambda m: "" if SOURCES.search(m[0]) else m[0], text, flags=re.S)
    text = re.sub(r"[ \t]*//[^\n]*", lambda m: "" if SOURCES.search(m[0]) else m[0], text)
    return re.sub(r"\n[ \t]*\n([ \t]*\n)+", "\n\n", text)
for f in FILES:
    out = here / "moono" / f
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(scrub(clean((seque / f).read_text())))
