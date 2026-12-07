# SPDX-License-Identifier: Apache-2.0
# Builds a small XLSX the way spreadsheet programs do (zlib DEFLATE with dynamic Huffman blocks, shared and
# inline strings, a rich-text string, numbers, an empty cell, an entity) for the import tests.
import sys, zipfile
sheet = """<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<worksheet xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main"><sheetData>
<row r="1"><c r="A1" t="s"><v>0</v></c><c r="B1" t="s"><v>1</v></c><c r="C1" t="s"><v>2</v></c><c r="D1" t="s"><v>3</v></c><c r="E1" t="s"><v>4</v></c><c r="F1" t="s"><v>5</v></c></row>
<row r="2"><c r="A2" t="s"><v>6</v></c><c r="B2" t="inlineStr"><is><t>P1.1</t></is></c><c r="C2" t="str"><v>P2.1</v></c><c r="D2" t="s"><v>7</v></c><c r="E2"><v>460.5</v></c><c r="F2" t="s"><v>8</v></c></row>
<row r="4"><c r="A4" t="s"><v>9</v></c><c r="B4" t="s"><v>10</v></c><c r="C4" t="s"><v>11</v></c><c r="E4"><v>300</v></c><c r="F4" t="inlineStr"><is><r><t>SP</t></r><r><t xml:space="preserve">ARE &amp; 1</t></r></is></c></row>
</sheetData></worksheet>"""
strings = ["Wire", "From", "To", "Colour", "Length (mm)", "Signal", "W1", "RD", "28V", "W9", "P1.4", "P2.5"]
sst = '<?xml version="1.0" encoding="UTF-8"?><sst xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main">' + "".join(f"<si><t>{s}</t></si>" for s in strings) + "</sst>"
wb = '<?xml version="1.0"?><workbook xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main" xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships"><sheets><sheet name="List" sheetId="1" r:id="rId7"/></sheets></workbook>'
rels = '<?xml version="1.0"?><Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId7" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet" Target="worksheets/list.xml"/></Relationships>'
with zipfile.ZipFile(sys.argv[1], "w", zipfile.ZIP_DEFLATED) as z:
    z.writestr("[Content_Types].xml", '<?xml version="1.0"?><Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"/>')
    z.writestr("xl/workbook.xml", wb)
    z.writestr("xl/_rels/workbook.xml.rels", rels)
    z.writestr("xl/sharedStrings.xml", sst)
    z.writestr("xl/worksheets/list.xml", sheet + "<!--" + "padding " * 400 + "-->")
