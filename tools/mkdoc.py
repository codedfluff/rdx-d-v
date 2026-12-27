"""A .docx as other programs write it, for tests: styles on styles, themes,
numbering, a table with joined cells, a picture, fields, tracked changes."""
import io
import sys
import zipfile

from PIL import Image

# (a part of) what has to be read from it
FOREIGN = ["1. one", "2. two", "  a) inner", "3. three", "in between", "1. again one", "- dot"]
W = 'xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main" xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships" xmlns:wp="http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing" xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main" xmlns:pic="http://schemas.openxmlformats.org/drawingml/2006/picture" xmlns:mc="http://schemas.openxmlformats.org/markup-compatibility/2006"'
DOCS = "http://schemas.openxmlformats.org/officeDocument/2006/relationships"


def run(text, look=""):
    return '<w:r>%s<w:t xml:space="preserve">%s</w:t></w:r>' % ("<w:rPr>%s</w:rPr>" % look if look else "", text)


def para(inside, form=""):
    return "<w:p>%s%s</w:p>" % ("<w:pPr>%s</w:pPr>" % form if form else "", inside)


def cell(inside, form=""):
    return "<w:tc><w:tcPr>%s</w:tcPr>%s</w:tc>" % (form, inside)


def item(text, num, level=0):
    return para(run(text), '<w:pStyle w:val="ListParagraph"/><w:numPr><w:ilvl w:val="%d"/><w:numId w:val="%d"/></w:numPr>' % (level, num))


def foreign(path):
    picture = io.BytesIO()
    Image.new("RGB", (60, 40), (200, 40, 40)).save(picture, "PNG")
    drawing = '<w:r><w:drawing><wp:inline><wp:extent cx="1270000" cy="635000"/><wp:docPr id="1" name="p"/><a:graphic><a:graphicData uri="x"><pic:pic><pic:blipFill><a:blip r:embed="rId7"/></pic:blipFill></pic:pic></a:graphicData></a:graphic></wp:inline></w:drawing></w:r>'
    body = "".join([
        para(run("Report &amp; more"), '<w:pStyle w:val="Title"/>'),
        para(run("First part"), '<w:pStyle w:val="Berschrift1"/>'),
        para(run("Plain, ") + run("bold", "<w:b/>") + run(" and ") + run("red italics", '<w:i/><w:color w:val="FF0000"/><w:sz w:val="32"/>') + run(" H") + run("2", '<w:vertAlign w:val="subscript"/>') + run("O ") + run("marked", '<w:highlight w:val="yellow"/>') + run(" capitals", "<w:caps/>") + run("unseen", "<w:vanish/>") + "."
             .replace(".", run(".")), '<w:jc w:val="both"/>'),
        para('<w:hyperlink r:id="rId5"><w:r><w:rPr><w:rStyle w:val="Hyperlink"/></w:rPr><w:t>a link</w:t></w:r></w:hyperlink>' + run(" and ") + '<w:del w:id="1"><w:r><w:delText>gone</w:delText></w:r></w:del><w:ins w:id="2">' + run("kept") + "</w:ins>" + "<w:r><w:tab/><w:t>tabbed</w:t><w:br/><w:t>next line</w:t></w:r>"),
        item("one", 3), item("two", 3), item("inner", 3, 1), item("three", 3), para(run("in between")), item("again one", 4), item("dot", 5),
        '<w:tbl><w:tblPr><w:tblStyle w:val="TableGrid"/></w:tblPr><w:tblGrid><w:gridCol w:w="2000"/><w:gridCol w:w="3000"/><w:gridCol w:w="2500"/></w:tblGrid>'
        "<w:tr>" + cell(para(run("wide head", "<w:b/>")), '<w:gridSpan w:val="2"/><w:shd w:val="clear" w:color="auto" w:fill="DDEEFF"/>') + cell(para(run("c"))) + "</w:tr>"
        "<w:tr>" + cell(para(run("1"))) + cell(para(run("two")) + para(run("paragraphs"))) + cell("<w:p/>") + "</w:tr></w:tbl>",
        para(drawing),
        para(run("before") + '<w:r><w:br w:type="page"/></w:r>' + run("on page two")),
        para('<w:r><w:fldChar w:fldCharType="begin"/></w:r><w:r><w:instrText> DATE </w:instrText></w:r><w:r><w:fldChar w:fldCharType="separate"/></w:r>' + run("7 May") + '<w:r><w:fldChar w:fldCharType="end"/></w:r>'),
        "<w:sdt><w:sdtPr/><w:sdtContent>" + para(run("in a control")) + "</w:sdtContent></w:sdt>",
        '<mc:AlternateContent><mc:Choice Requires="x"/><mc:Fallback/></mc:AlternateContent>',
        '<w:sectPr><w:headerReference w:type="default" r:id="rId8"/><w:footerReference w:type="default" r:id="rId9"/><w:pgSz w:w="12240" w:h="15840"/><w:pgMar w:top="1440" w:right="1080" w:bottom="1440" w:left="1080"/></w:sectPr>'])
    levels = lambda *kinds: "".join('<w:lvl w:ilvl="%d"><w:start w:val="1"/><w:numFmt w:val="%s"/></w:lvl>' % x for x in enumerate(kinds))
    style = lambda i, name, based, inside, more="": '<w:style w:type="paragraph" %s w:styleId="%s"><w:name w:val="%s"/>%s%s</w:style>' % (more, i, name, '<w:basedOn w:val="%s"/>' % based if based else "", inside)
    links = [(5, "hyperlink", "https://example.com/a?b=1&amp;c=2", ' TargetMode="External"'), (7, "image", "media/image1.png", ""), (8, "header", "header1.xml", ""), (9, "footer", "footer1.xml", "")]
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("[Content_Types].xml", "<Types/>")
        z.writestr("word/document.xml", '<?xml version="1.0"?><w:document %s><w:body>%s</w:body></w:document>' % (W, body))
        z.writestr("word/_rels/document.xml.rels", "<Relationships>%s</Relationships>" % "".join('<Relationship Id="rId%d" Type="%s/%s" Target="%s"%s/>' % (n, DOCS, kind, to, more) for n, kind, to, more in links))
        z.writestr("word/styles.xml", '<w:styles %s><w:docDefaults><w:rPrDefault><w:rPr><w:rFonts w:asciiTheme="minorHAnsi"/><w:sz w:val="22"/></w:rPr></w:rPrDefault><w:pPrDefault><w:pPr><w:spacing w:after="160" w:line="259" w:lineRule="auto"/></w:pPr></w:pPrDefault></w:docDefaults>%s</w:styles>' % (W, "".join([
            style("Normal", "Normal", "", "", 'w:default="1"'), style("Title", "Title", "Normal", '<w:rPr><w:sz w:val="56"/></w:rPr>'),
            style("Berschrift1", "heading 1", "Normal", '<w:pPr><w:spacing w:before="240" w:after="0"/></w:pPr><w:rPr><w:rFonts w:ascii="Cambria"/><w:color w:val="2E74B5"/><w:sz w:val="32"/></w:rPr>'),
            style("ListParagraph", "List Paragraph", "Normal", '<w:pPr><w:ind w:left="720"/><w:contextualSpacing/></w:pPr>')])))
        z.writestr("word/numbering.xml", '<w:numbering %s><w:abstractNum w:abstractNumId="0">%s</w:abstractNum><w:abstractNum w:abstractNumId="1">%s</w:abstractNum><w:num w:numId="3"><w:abstractNumId w:val="0"/></w:num><w:num w:numId="4"><w:abstractNumId w:val="0"/></w:num><w:num w:numId="5"><w:abstractNumId w:val="1"/></w:num></w:numbering>' % (W, levels("decimal", "lowerLetter"), levels("bullet", "bullet")))
        z.writestr("word/header1.xml", "<w:hdr %s>%s</w:hdr>" % (W, para(run("The head &lt;1&gt;"))))
        z.writestr("word/footer1.xml", "<w:ftr %s>%s</w:ftr>" % (W, para(run("Page ") + '<w:fldSimple w:instr=" PAGE ">' + run("1") + "</w:fldSimple>")))
        z.writestr("word/media/image1.png", picture.getvalue())


if __name__ == "__main__":
    foreign(sys.argv[1])
