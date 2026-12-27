"""Spreadsheets as other programs write them, for tests: .xlsx files made here
with shared strings, shared formulas, theme colours and name spaces."""
import os
import re
import zipfile
from xml.sax.saxutils import escape

HERE = os.path.dirname(os.path.abspath(__file__))
MAIN = 'xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main" xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships"'
DOCS = "http://schemas.openxmlformats.org/officeDocument/2006/relationships"


def book(path, sheets, strings="", styles="", names=""):
    """sheets: name -> the XML inside <worksheet>"""
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("[Content_Types].xml", "<Types/>")
        z.writestr("xl/workbook.xml", '<?xml version="1.0"?><workbook %s><workbookPr/><sheets>%s</sheets><definedNames>%s</definedNames></workbook>' % (
            MAIN, "".join('<sheet name="%s" sheetId="%d" r:id="rId%d"/>' % (escape(n), i + 1, i + 10) for i, n in enumerate(sheets)), names))
        z.writestr("xl/_rels/workbook.xml.rels", "<Relationships>%s</Relationships>" % "".join('<Relationship Id="rId%d" Type="%s/worksheet" Target="worksheets/sheet%d.xml"/>' % (i + 10, DOCS, i + 1) for i in range(len(sheets))))
        z.writestr("xl/sharedStrings.xml", "<sst %s>%s</sst>" % (MAIN, strings))
        z.writestr("xl/styles.xml", "<styleSheet %s>%s</styleSheet>" % (MAIN, styles))
        for i, inside in enumerate(sheets.values()):
            z.writestr("xl/worksheets/sheet%d.xml" % (i + 1), "<worksheet %s>%s</worksheet>" % (MAIN, inside))


def foreign(path):
    """What other programs do and RDX does not when it writes."""
    book(path, {
        "Data & more": '<sheetViews><sheetView><pane ySplit="1" topLeftCell="A2" state="frozen"/></sheetView></sheetViews><cols><col min="2" max="3" width="20" customWidth="1"/></cols><sheetData>'
                       '<row r="1"><c r="A1" t="s"><v>0</v></c><c r="B1" t="s"><v>1</v></c></row>'
                       '<row r="2"><c r="A2" s="1"><v>46383</v></c><c r="B2" s="2"><v>2.5</v></c><c r="C2"><f t="shared" ref="C2:C4" si="0">B2*2</f><v>5</v></c></row>'
                       '<row r="3"><c r="B3"><v>4</v></c><c r="C3"><f t="shared" si="0"/><v>8</v></c><c r="D3"><f>SUM(Two!A1:A3)*Tax</f><v>99</v></c></row>'
                       '<row r="4"><c r="B4"><v>5</v></c><c r="C4"><f t="shared" si="0"/><v>10</v></c><c r="D4"><f>CUBEVALUE("x")</f><v>42</v></c><c r="E4" t="str"><f>_xlfn.CONCAT("a","b")</f><v>ab</v></c>'
                       '<c r="F4" t="b"><v>1</v></c><c r="G4" t="e"><v>#N/A</v></c><c t="inlineStr"><is><t>in line</t></is></c></row></sheetData><mergeCells><mergeCell ref="A6:C7"/></mergeCells>',
        "Two": "<sheetData><row><c><v>1</v></c><c><v>0.5</v></c></row><row><c><v>2</v></c></row></sheetData>",
    }, '<si><t>Name</t></si><si><r><rPr><b/></rPr><t>Rich </t></r><r><t xml:space="preserve"> text</t></r><rPh sb="0" eb="1"><t>no</t></rPh></si>',
        '<numFmts count="1"><numFmt numFmtId="164" formatCode="0.0&quot; kg&quot;"/></numFmts><fonts><font/><font><b/><color rgb="FFFF0000"/></font></fonts><fills><fill><patternFill patternType="none"/></fill><fill><patternFill patternType="solid"><fgColor theme="4" tint="0.5"/></patternFill></fill></fills>'
        '<borders><border/></borders><cellXfs><xf numFmtId="0"/><xf numFmtId="14"/><xf numFmtId="164" fontId="1" fillId="1"><alignment horizontal="center"/></xf></cellXfs>',
        '<definedName name="Tax">Two!$B$1</definedName>')


FOREIGN = ["Name,Rich  text,,,,,,", "12/27/2026,2.5 kg,5,,,,,", ",4,8,1.5,,,,", ",5,10,42,ab,TRUE,#N/A,in line"]


def formulas(path):
    """tools/formulas.txt as a book; returns each formula and what it has to give (from row 100 on, column F)."""
    cells, want, results = {}, [], []
    for line in open(os.path.join(HERE, "formulas.txt"), encoding="utf-8"):
        line = line.rstrip("\n")
        if line.startswith(";") or not line:
            continue
        if line[0] == "=":
            formula, gives = line.split("\t")
            want.append(gives[1:-1] if gives[0] == '"' else gives)
            results.append(formula[1:])
        else:
            cells[line.split(" ", 1)[0]] = line.split(" ", 1)[1]
    rows = {}
    for name, value in sorted(cells.items()):
        day = {"2026-12-27": 46383, "2024-02-29": 45351, "14:30": 14.5 / 24}.get(value, value)
        inside = "<f>%s</f>" % value[1:] if value[0] == "=" else "<v>%s</v>" % day if re.match(r"[\d.]+$", str(day)) else None
        rows.setdefault(int(name[1:]), []).append('<c r="%s">%s</c>' % (name, inside) if inside else '<c r="%s" t="inlineStr"><is><t>%s</t></is></c>' % (name, value))
    for i, f in enumerate(results):  # (below, where the cells above do not mean them)
        rows[100 + i] = ['<c r="F%d"><f>%s</f></c>' % (100 + i, escape(f))]
    book(path, {"Sheet1": "<sheetData>%s</sheetData>" % "".join('<row r="%d">%s</row>' % (n, "".join(c)) for n, c in sorted(rows.items()))})
    return list(zip(results, want))
