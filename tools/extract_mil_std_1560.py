# SPDX-License-Identifier: Apache-2.0
"""Extract the insert arrangements of MIL-STD-1560C (contact IDs, X/Y positions, contact sizes, service rating)
into data/libraries/builtin/connectors/d38999_arrangements.lua for the D38999 generator (SPEC LIB-08a, D-13).

Usage:  python tools/extract_mil_std_1560.py MIL-STD-1560C_CHG-2.pdf [output.lua] [report.txt]

Needs PyMuPDF (pip install pymupdf). The PDF is the public DoD standard (everyspec.com); it is not stored in
the repository. The script checks every arrangement against its own summary table (number of contacts per
size) and writes only arrangements that pass; the report lists the rest.
"""
import re
import sys
from collections import OrderedDict

import pymupdf

NUM = r"([+-]?\s?\.?\d*\.?\d+)"
# "<id> <x inch> (<x mm>) <y inch> (<y mm>)"
ROW = re.compile(r"(?<![\w.])([A-Za-z]{1,2}|\d{1,3})\s+" + NUM + r"\s*\(\s*[\d.]+\s*\)\s+" + NUM + r"\s*\(\s*[\d.]+\s*\)")
ARR = re.compile(r"\(Insert arrangement (\d{1,2})-(\d{1,3})\)")
FIG = re.compile(r"Insert arrangement, electrical connector, shell size (\d{1,2})\s*\(([^)]*)\)", re.S)
SIZE_TOKEN = r"(22D|22M|23-22|22|20|16|12|10|8|4)(?:\s*(coax|twinax|quadrax|triax|fiber|optic))?"


def number(text):
    return float(text.replace(" ", ""))


def parse(pdf):
    doc = pymupdf.open(pdf)
    arrangements = OrderedDict()
    for pno in range(doc.page_count):
        text = doc[pno].get_text()
        heads = list(ARR.finditer(text))
        if not heads:
            continue
        fig = FIG.search(text)
        series = re.sub(r"\s+", " ", fig.group(2)) if fig else ""
        inactive = "Inactive for new design" in text
        # Coordinates: everything after the first heading until the summary header "Shell size".
        for h_i, h in enumerate(heads):
            key = f"{int(h.group(1))}-{int(h.group(2))}"
            end = heads[h_i + 1].start() if h_i + 1 < len(heads) else len(text)
            body = text[h.end():end]
            cut = body.find("Shell \nsize")
            coords = body if cut < 0 else body[:cut]
            a = arrangements.setdefault(key, {"shell": int(h.group(1)), "arr": int(h.group(2)), "contacts": OrderedDict(),
                                              "groups": [], "service": set(), "series": series, "inactive": False, "pages": []})
            a["pages"].append(pno + 1)
            a["inactive"] = a["inactive"] or inactive
            for m in ROW.finditer(coords):
                cid = m.group(1)
                xy = (number(m.group(2)), number(m.group(3)))
                if cid in a["contacts"] and a["contacts"][cid] != xy:
                    # Evident typo in the standard (e.g. 23-32 lists "J" twice; the second is the lower-case
                    # centre contact "j"). Accept only when the other case is unused, and report it.
                    alt = cid.lower() if cid.isupper() else cid.upper()
                    if alt not in a["contacts"]:
                        a.setdefault("notes", []).append(f"duplicate ID {cid} read as {alt}")
                        cid = alt
                a["contacts"].setdefault(cid, xy)
    # Summary tables may stand anywhere on the page (before the coordinates on a figure's first page).
    for pno in range(doc.page_count):
        text = doc[pno].get_text()
        # A summary row starts with "<shell>" and "-<arrangement>" on their own lines (coordinates always have a
        # decimal point, so they cannot match). The header may end in "Supersedes" or "Standard contact".
        for m in re.finditer(r"\n\s*(\d{1,2})\s*\n\s*-\s*(\d{1,3})\s*\n", text):
            key = f"{int(m.group(1))}-{int(m.group(2))}"
            if key in arrangements:
                parse_summary(arrangements[key], text[m.end():])
    # Second pass for tables printed without the dash ("19 / 18"), only where nothing was found; the count check
    # in assign_sizes rejects any false match.
    for pno in range(doc.page_count):
        text = doc[pno].get_text()
        for m in re.finditer(r"\n\s*(\d{1,2})\s*\n\s*(\d{1,3})\s*\n", text):
            key = f"{int(m.group(1))}-{int(m.group(2))}"
            if key in arrangements and not arrangements[key]["groups"] and pno + 1 in arrangements[key]["pages"]:
                parse_summary(arrangements[key], text[m.end():])
    return arrangements


def clean_location(loc):
    """Removes notes, part numbers and words that are not contact IDs; keeps Twinax/Coax as a size modifier."""
    l = re.sub(r"NOTE:.*", "", loc, flags=re.S | re.I)
    l = re.sub(r"\(?see\s+note\)?|note\)", " ", l, flags=re.I)
    l = re.sub(r"SAE-AS\d+\s*/\s*\d+(-\d+)?|M\d+/\d+(-\d+)?|\b\d{5}-\d{3}\b", " ", l)
    l = re.sub(r"\b(pin|socket)\b", " ", l, flags=re.I)
    l = re.sub(r"-{2,}", " ", l)
    kind = ""
    m = re.search(r"\b(twinax|coax|triax|quadrax)\b", l, re.I)
    if m:
        kind = m.group(1).lower()
        l = l[: m.start()] + " " + l[m.end():]
    l = re.sub(r"\ball\s+others?\b|^\s*others?\s*$", "All others", l.strip(), flags=re.I)
    return re.sub(r"\s+", " ", l).strip(" ,"), kind


def parse_summary(a, text):
    """Rows after the shell and arrangement number: groups of (count, size, service, location...)."""
    if a["groups"]:
        return
    t = re.sub(r"Downloaded from https://www.everyspec.com", " ", text)
    t = re.split(r"FIGURE \d", t)[0]
    toks = [x.strip() for x in t.split("\n") if x.strip()]
    i = 0
    while i + 2 < len(toks):
        if not re.fullmatch(r"\d{1,3}", toks[i]):
            i += 1
            continue
        count = int(toks[i])
        m = re.fullmatch(SIZE_TOKEN, toks[i + 1], re.I)
        if not m:
            i += 1
            continue
        size = m.group(1) + ((" " + m.group(2).lower()) if m.group(2) else "")
        j = i + 2
        service = ""
        if j < len(toks) and re.fullmatch(r"(M|N|I|II|III|D|E|-|Coax|.*)", toks[j]) and len(toks[j]) <= 4:
            service = toks[j]
            j += 1
        loc = []
        while j < len(toks) and not (re.fullmatch(r"\d{1,3}", toks[j]) and j + 1 < len(toks) and re.fullmatch(SIZE_TOKEN, toks[j + 1], re.I)):
            if re.match(r"(MS|NAS|M\d)", toks[j]) or toks[j].startswith("FIGURE"):
                break
            loc.append(toks[j])
            j += 1
        location, kind = clean_location(" ".join(loc))
        if kind and " " not in size:
            size += " " + kind
        a["groups"].append({"count": count, "size": size, "location": location})
        if service:
            a["service"].add(service)
        i = j


def expand_location(loc, ids):
    """'All', 'All others', 'C, G, L, M', '1 thru 6', 'A-H' -> set of ids (None = all others)."""
    l = loc.strip().rstrip(",")
    if not l or l.lower().startswith("all others"):
        return None
    if l.lower() == "all":
        return set(ids)
    out = set()
    for part in re.split(r",|\band\b", l):
        p = part.strip()
        if not p:
            continue
        m = re.fullmatch(r"(\w+)\s*(?:thru|through|-|to)\s*(\w+)", p)
        if m and m.group(1) in ids and m.group(2) in ids:
            lst = list(ids)
            a, b = lst.index(m.group(1)), lst.index(m.group(2))
            out.update(lst[min(a, b): max(a, b) + 1])
            continue
        for word in p.split():
            if word in ids:
                out.add(word)
            elif all(ch in ids for ch in word):  # commas lost in the PDF text: "LM" = "L, M"
                out.update(word)
            else:
                return "bad:" + p
    return out


def assign_sizes(a):
    ids = list(a["contacts"].keys())
    sizes = {}
    others = None
    for g in a["groups"]:
        s = expand_location(g["location"], ids)
        if isinstance(s, str):
            return None, f"cannot read location '{g['location']}'"
        if s is None:
            others = g
            continue
        for cid in s:
            sizes[cid] = g["size"]
    if others:
        for cid in ids:
            sizes.setdefault(cid, others["size"])
    if len(a["groups"]) == 1:
        sizes = {cid: a["groups"][0]["size"] for cid in ids}
    expected = sum(g["count"] for g in a["groups"])
    if expected != len(ids):
        return None, f"{len(ids)} coordinates, summary says {expected}"
    for g in a["groups"]:
        n = sum(1 for v in sizes.values() if v == g["size"])
        if n != sum(x["count"] for x in a["groups"] if x["size"] == g["size"]):
            return None, f"size {g['size']}: {n} assigned, summary says {g['count']}"
    return sizes, None


def lua_string(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def main():
    pdf = sys.argv[1]
    out = sys.argv[2] if len(sys.argv) > 2 else "d38999_arrangements.lua"
    report = sys.argv[3] if len(sys.argv) > 3 else None
    arrs = parse(pdf)
    good, bad = [], []
    for key, a in arrs.items():
        if a["shell"] % 2 == 0:  # series II shell sizes (8, 10, ...) are not D38999 series III/IV
            continue
        sizes, err = assign_sizes(a)
        if err:
            bad.append(f"{key} (pages {a['pages']}): {err}; groups {a['groups']}")
        else:
            good.append((key, a, sizes))
            for n in a.get("notes", []):
                bad.append(f"{key}: accepted with correction: {n}")
    lines = [
        "-- SPDX-" "License-Identifier: Apache-2.0",  # split so that REUSE does not read it as this file's header
        "-- GENERATED by tools/extract_mil_std_1560.py from MIL-STD-1560C w/Change 2 (6 December 2018), public DoD",
        "-- interface standard. Do not edit: fix the extractor and regenerate.",
        "-- Positions are inches, true position, front face of the pin insert (socket insert is the mirror image).",
        "return {",
    ]
    for key, a, sizes in good:
        svc = ",".join(sorted(a["service"]))
        lines.append(f'  ["{key}"] = {{ shell = {a["shell"]}, service = {lua_string(svc)}, inactive = {str(a["inactive"]).lower()}, contacts = {{')
        for cid, (x, y) in a["contacts"].items():
            lines.append(f"    {{ {lua_string(cid)}, {x:.4f}, {y:.4f}, {lua_string(sizes[cid])} }},")
        lines.append("  } },")
    lines.append("}")
    with open(out, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    msg = f"{len(good)} arrangements written to {out}; {len(bad)} rejected"
    print(msg)
    if report:
        with open(report, "w", encoding="utf-8") as f:
            f.write(msg + "\n" + "\n".join(bad) + "\n")
    for b in bad[:60]:
        print("  REJECTED", b)


if __name__ == "__main__":
    main()
