"""Exercise mixed document/image GSA1 byte-exact archive paths on a native GPU/CPU scheduler.

All fixtures are synthetic and deterministic; runtime needs only Python's
standard library and the existing native shpack executable. Ordinary documents
are CPU Zstd or exact STORE, not claims of document-aware recompression.
"""
import argparse
from base64 import b64decode
from hashlib import sha256
from io import BytesIO
import gzip
import json
import os
from pathlib import Path
import re
import stat
from struct import pack, unpack_from
import subprocess
import tempfile
from xml.etree import ElementTree
from zipfile import ZIP_DEFLATED, ZipFile, ZipInfo

from backend import BUDGET, DEVICE, PACK
from test_interop import raster, with_metadata, original_png
from test_source_exact import make_bmp

# Small real, synthetic images generated once with Pillow. No external files
# or Pillow runtime dependency. Includes EXIF, multi-page and animated inputs.
IMAGES = {
    "photo.jpg":
        "/9j/4AAQSkZJRgABAQAAAQABAAD/4QBARXhpZgAATU0AKgAAAAgAAgEOAAIAAAASAAAAJgESAAMAAAABAAYAAAAAAABTeW50aGV0"
        "aWMgZml4dHVyZQD/2wBDAAgFBgcGBQgHBgcJCAgJDBMMDAsLDBgREg4THBgdHRsYGxofIywlHyEqIRobJjQnKi4vMTIxHiU2OjYw"
        "OiwwMTD/2wBDAQgJCQwKDBcMDBcwIBsgMDAwMDAwMDAwMDAwMDAwMDAwMDAwMDAwMDAwMDAwMDAwMDAwMDAwMDAwMDAwMDAwMDD/"
        "wAARCAAHAAgDASIAAhEBAxEB/8QAHwAAAQUBAQEBAQEAAAAAAAAAAAECAwQFBgcICQoL/8QAtRAAAgEDAwIEAwUFBAQAAAF9AQID"
        "AAQRBRIhMUEGE1FhByJxFDKBkaEII0KxwRVS0fAkM2JyggkKFhcYGRolJicoKSo0NTY3ODk6Q0RFRkdISUpTVFVWV1hZWmNkZWZn"
        "aGlqc3R1dnd4eXqDhIWGh4iJipKTlJWWl5iZmqKjpKWmp6ipqrKztLW2t7i5usLDxMXGx8jJytLT1NXW19jZ2uHi4+Tl5ufo6erx"
        "8vP09fb3+Pn6/8QAHwEAAwEBAQEBAQEBAQAAAAAAAAECAwQFBgcICQoL/8QAtREAAgECBAQDBAcFBAQAAQJ3AAECAxEEBSExBhJB"
        "UQdhcRMiMoEIFEKRobHBCSMzUvAVYnLRChYkNOEl8RcYGRomJygpKjU2Nzg5OkNERUZHSElKU1RVVldYWVpjZGVmZ2hpanN0dXZ3"
        "eHl6goOEhYaHiImKkpOUlZaXmJmaoqOkpaanqKmqsrO0tba3uLm6wsPExcbHyMnK0tPU1dbX2Nna4uPk5ebn6Onq8vP09fb3+Pn6"
        "/9oADAMBAAIRAxEAPwCp4Y+HsfyfKn6UUUU6FWfJucuT5xjPqq98/9k=",
    "progressive.jpeg":
        "/9j/4AAQSkZJRgABAQAAAQABAAD/2wBDAAgFBgcGBQgHBgcJCAgJDBMMDAsLDBgREg4THBgdHRsYGxofIywlHyEqIRobJjQnKi4v"
        "MTIxHiU2OjYwOiwwMTD/2wBDAQgJCQwKDBcMDBcwIBsgMDAwMDAwMDAwMDAwMDAwMDAwMDAwMDAwMDAwMDAwMDAwMDAwMDAwMDAw"
        "MDAwMDAwMDD/wgARCAAHAAgDASIAAhEBAxEB/8QAFQABAQAAAAAAAAAAAAAAAAAAAAP/xAAVAQEBAAAAAAAAAAAAAAAAAAAAA//a"
        "AAwDAQACEAMQAAABiEv/xAAXEAADAQAAAAAAAAAAAAAAAAAAAQQF/9oACAEBAAEFAps9H//EABgRAAIDAAAAAAAAAAAAAAAAAAAE"
        "AxMx/9oACAEDAQE/AU3JqtP/xAAXEQADAQAAAAAAAAAAAAAAAAAAAQIR/9oACAECAQE/AYp4f//EABQQAQAAAAAAAAAAAAAAAAAA"
        "AAD/2gAIAQEABj8Cf//EABYQAQEBAAAAAAAAAAAAAAAAACEAAf/aAAgBAQABPyExl//aAAwDAQACAAMAAAAQ+//EABURAQEAAAAA"
        "AAAAAAAAAAAAAAAR/9oACAEDAQE/EID/AP/EABURAQEAAAAAAAAAAAAAAAAAAABB/9oACAECAQE/EL7/xAAVEAEBAAAAAAAAAAAA"
        "AAAAAAAA4f/aAAgBAQABPxCSv//Z",
    "alpha.webp":
        "UklGRiwAAABXRUJQVlA4TCAAAAAvB4ABELmM6H/sIqL/ASEB4Yz/JyULpmMiNmICAG+9Aw==",
    "photo-lossy.webp":
        "UklGRkQAAABXRUJQVlA4IDgAAADQAQCdASoIAAcAAkA4JagCdAD0MYtAAAD++gjCiDncitHK40XcD3J/EO4f++wX1a/uZ/7T+OCI"
        "AA==",
    "multipage.tiff":
        "SUkqAAgAAAALAAABBAABAAAACAAAAAEBBAABAAAABwAAAAIBAwADAAAAkgAAAAMBAwABAAAAAQAAAAYBAwABAAAAAgAAAA4BAgAY"
        "AAAAmAAAABEBBAABAAAAsAAAABUBAwABAAAAAwAAABYBBAABAAAABwAAABcBBAABAAAAqAAAABwBAwABAAAAAQAAAGgBAAAIAAgA"
        "CABTeW50aGV0aWMgVElGRiBtZXRhZGF0YQAAAAAdABE6ACJXADN0AESRAFWuAGbLAHcAJREdJSI6JTNXJUR0JVWRJWauJXfLJYgA"
        "SiIdSjM6SkRXSlV0SmaRSneuSojLSpkAbzMdb0Q6b1VXb2Z0b3eRb4iub5nLb6oAlEQdlFU6lGZXlHd0lIiRlJmulKrLlLsAuVUd"
        "uWY6uXdXuYh0uZmRuaquubvLucwA3mYd3nc63ohX3pl03qqR3ruu3szL3t0AAAAAAAAAAElJKgAIAAAACwAAAQQAAQAAAAgAAAAB"
        "AQQAAQAAAAcAAAACAQMAAwAAAPIBAAADAQMAAQAAAAEAAAAGAQMAAQAAAAIAAAAOAQIAGAAAAPgBAAARAQQAAQAAABACAAAVAQMA"
        "AQAAAAMAAAAWAQQAAQAAAAcAAAAXAQQAAQAAAKgAAAAcAQMAAQAAAAEAAAAAAAAACAAIAAgAU3ludGhldGljIFRJRkYgbWV0YWRh"
        "dGEAAN5mHd53Ot6IV96ZdN6qkd67rt7My97dALlVHblmOrl3V7mIdLmZkbmqrrm7y7nMAJREHZRVOpRmV5R3dJSIkZSZrpSqy5S7"
        "AG8zHW9EOm9VV29mdG93kW+Irm+Zy2+qAEoiHUozOkpEV0pVdEpmkUp3rkqIy0qZACURHSUiOiUzVyVEdCVVkSVmriV3yyWIAAAA"
        "HQAROgAiVwAzdABEkQBVrgBmywB3AAAAAAAAAAA=",
    "animated.gif":
        "R0lGODlhCAAHAIUAAA4ACA5KKg6UTA7ebgAlER0lIgBvMx1vRAC5VR25ZjoAIjolMzpKRDpvVTqUZjq5dzreiFcAM1clRFdKVVdv"
        "ZleUd1e5iFfemXQARHQlVXRKZnRvd3SUiHS5mXTeqpEAVZElZpFKd5FviJGUmZG5qpHeu64AZq4ld65KiK5vma6Uqq65u67ezMsA"
        "d8sliMtKmctvqsuUu8u5zMve3QAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAACH/C05FVFNDQVBFMi4wAwEBAAAh"
        "+QQACgAAACwAAAAACAAHAAAIQgABAFAQAcMHEy0IFFggIQOIEy4CBGAwQUMIFC8MHGhAYYOIFDAECHBQgcMIFTEQJHhgoQOJFTIG"
        "DIBwwUMJFjMCAgAh+QQBEQA0ACwAAAAACAAHAIUOAAgOSioOlEwO3m4AJREdJSIAbzMdb0QAuVUduWY6ACI6JTM6SkQ6b1U6lGY6"
        "uXc63ohXADNXJURXSlVXb2ZXlHdXuYhX3pl0AER0JVV0SmZ0b3d0lIh0uZl03qqRAFWRJWaRSneRb4iRlJmRuaqR3ruuAGauJXeu"
        "Soiub5mulKquubuu3szLAHfLJYjLSpnLb6rLlLvLuczL3t0AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAIQgBb"
        "mPiAIYICAABcnACRQcKCAgReoAihYQKDAAFgpBCxgUKDAwZiqBjBoYIDAQJkrCDRwcKDBAhmsCjh4QKEAQMCAgA7",
    "animated.png":
        "iVBORw0KGgoAAAANSUhEUgAAAAgAAAAHCAYAAAA1WQxeAAAACGFjVEwAAAACAAAAAYSKo+YAAAAaZmNUTAAAAAAAAAAIAAAABwAA"
        "AAAAAAAAAAEACgAApsZ5/wAAAB5JREFUeJxjZGBgYJBlEBTEhVkYVAUFGRhw4yGhAABOXgkRdgLpygAAABpmY1RMAAAAAQAAAAgA"
        "AAAHAAAAAAAAAAAAEQBkAAAfHOKDAAAAIWZkQVQAAAACeJxjPM1QXv6Y4f17XJiFQVVQkAEPGBIKAE/tFsSfrr1oAAAAAElFTkSu"
        "QmCC",
    "photo.avif":
        "AAAAIGZ0eXBhdmlmAAAAAGF2aWZtaWYxbWlhZk1BMUIAAADrbWV0YQAAAAAAAAAhaGRscgAAAAAAAAAAcGljdAAAAAAAAAAAAAAA"
        "AAAAAAAOcGl0bQAAAAAAAQAAAB5pbG9jAAAAAEQAAAEAAQAAAAEAAAETAAAAMwAAAChpaW5mAAAAAAABAAAAGmluZmUCAAAAAAEA"
        "AGF2MDFDb2xvcgAAAABqaXBycAAAAEtpcGNvAAAAFGlzcGUAAAAAAAAACAAAAAcAAAAQcGl4aQAAAAADCAgIAAAADGF2MUOBAAwA"
        "AAAAE2NvbHJuY2x4AAEADQAGgAAAABdpcG1hAAAAAAAAAAEAAQQBAoMEAAAAO21kYXQSAAoIGAi+aICGg0IyJReHh4YhhJJJJlAA"
        "AABIVFUuj8tBkNyEP/Ojbte7/9UhiP/7Ykg=",
}

PKG = "http://schemas.openxmlformats.org/package/2006/relationships"
REL = "http://schemas.openxmlformats.org/officeDocument/2006/relationships"
CONTENT = "http://schemas.openxmlformats.org/package/2006/content-types"
W = "http://schemas.openxmlformats.org/wordprocessingml/2006/main"
X = "http://schemas.openxmlformats.org/spreadsheetml/2006/main"
P = "http://schemas.openxmlformats.org/presentationml/2006/main"
A = "http://schemas.openxmlformats.org/drawingml/2006/main"
CP = "http://schemas.openxmlformats.org/package/2006/metadata/core-properties"
DC = "http://purl.org/dc/elements/1.1/"
TYPES = "application/vnd.openxmlformats-officedocument"


def zip_bytes(parts):
    out = BytesIO()
    with ZipFile(out, "w") as z:
        for name, data in sorted(parts.items()):
            info = ZipInfo(name, date_time=(2026, 1, 1, 0, 0, 0))
            z.writestr(info, data.encode("utf8") if isinstance(data, str) else data,
                       compress_type=ZIP_DEFLATED)
    return out.getvalue()


def relationships(*rows):
    return (f'<Relationships xmlns="{PKG}">'
            + "".join(f'<Relationship Id="{id}" Type="{type_}" Target="{target}"/>'
                      for id, type_, target in rows)
            + "</Relationships>")


def opc(main, content_type, parts, other_types=()):
    parts = {**parts, "docProps/core.xml":
             f'<cp:coreProperties xmlns:cp="{CP}" xmlns:dc="{DC}">'
             '<dc:title>Mica synthetic sample</dc:title><dc:creator>Fixture</dc:creator>'
             '</cp:coreProperties>'}
    parts["_rels/.rels"] = relationships(
        ("rId1", REL + "/officeDocument", main),
        ("rId2", PKG + "/metadata/core-properties", "docProps/core.xml"))
    types = [(main, content_type), ("docProps/core.xml",
              "application/vnd.openxmlformats-package.core-properties+xml"), *other_types]
    parts["[Content_Types].xml"] = (
        f'<Types xmlns="{CONTENT}">'
        '<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>'
        '<Default Extension="xml" ContentType="application/xml"/>'
        + "".join(f'<Override PartName="/{name}" ContentType="{type_}"/>' for name, type_ in types)
        + "</Types>")
    return zip_bytes(parts)


def docx():
    main = "word/document.xml"
    return opc(main, TYPES + ".wordprocessingml.document.main+xml",
               {main: f'<w:document xmlns:w="{W}"><w:body><w:p><w:r><w:t>'
                      'Mica byte exact sample</w:t></w:r></w:p><w:sectPr/>'
                      '</w:body></w:document>'})


def xlsx():
    main = "xl/workbook.xml"
    sheet = "xl/worksheets/sheet1.xml"
    return opc(main, TYPES + ".spreadsheetml.sheet.main+xml", {
        main: f'<workbook xmlns="{X}" xmlns:r="{REL}"><sheets>'
              '<sheet name="Example" sheetId="1" r:id="rId1"/></sheets></workbook>',
        "xl/_rels/workbook.xml.rels": relationships(("rId1", REL + "/worksheet", "worksheets/sheet1.xml")),
        sheet: f'<worksheet xmlns="{X}"><sheetData><row r="1">'
               '<c r="A1" t="inlineStr"><is><t>Mica example</t></is></c>'
               '<c r="B1"><v>42</v></c></row></sheetData></worksheet>'
    }, [(sheet, TYPES + ".spreadsheetml.worksheet+xml")])


def theme():
    colors = ("dk1", "lt1", "dk2", "lt2", "accent1", "accent2", "accent3",
              "accent4", "accent5", "accent6", "hlink", "folHlink")
    hexes = ("000000", "FFFFFF", "202830", "F0F0F0", "2468AC", "A34E35", "379661",
             "6A56AA", "D39C28", "258E8E", "0000FF", "800080")
    color_scheme = "".join(f'<a:{name}><a:srgbClr val="{hex_}"/></a:{name}>'
                           for name, hex_ in zip(colors, hexes))
    font = '<a:latin typeface="Arial"/><a:ea typeface=""/><a:cs typeface=""/>'
    fill = '<a:solidFill><a:schemeClr val="phClr"/></a:solidFill>'
    lines = "".join(f'<a:ln w="{w}">{fill}</a:ln>' for w in (6350, 12700, 19050))
    effects = '<a:effectStyle><a:effectLst/></a:effectStyle>' * 3
    return (f'<a:theme xmlns:a="{A}" name="Mica"><a:themeElements>'
            f'<a:clrScheme name="Mica">{color_scheme}</a:clrScheme>'
            f'<a:fontScheme name="Mica"><a:majorFont>{font}</a:majorFont>'
            f'<a:minorFont>{font}</a:minorFont></a:fontScheme>'
            f'<a:fmtScheme name="Mica"><a:fillStyleLst>{fill*3}</a:fillStyleLst>'
            f'<a:lnStyleLst>{lines}</a:lnStyleLst><a:effectStyleLst>{effects}</a:effectStyleLst>'
            f'<a:bgFillStyleLst>{fill*3}</a:bgFillStyleLst></a:fmtScheme>'
            '</a:themeElements></a:theme>')


def pptx():
    main = "ppt/presentation.xml"
    slide = "ppt/slides/slide1.xml"
    master = "ppt/slideMasters/slideMaster1.xml"
    layout = "ppt/slideLayouts/slideLayout1.xml"
    theme_path = "ppt/theme/theme1.xml"
    ns = f'xmlns:p="{P}" xmlns:a="{A}" xmlns:r="{REL}"'
    group = ('<p:nvGrpSpPr><p:cNvPr id="1" name=""/><p:cNvGrpSpPr/><p:nvPr/>'
             '</p:nvGrpSpPr><p:grpSpPr><a:xfrm><a:off x="0" y="0"/>'
             '<a:ext cx="0" cy="0"/><a:chOff x="0" y="0"/><a:chExt cx="0" cy="0"/>'
             '</a:xfrm></p:grpSpPr>')
    textbox = ('<p:sp><p:nvSpPr><p:cNvPr id="2" name="Sample text"/>'
               '<p:cNvSpPr txBox="1"/><p:nvPr/></p:nvSpPr><p:spPr><a:xfrm>'
               '<a:off x="914400" y="914400"/><a:ext cx="5000000" cy="600000"/>'
               '</a:xfrm><a:prstGeom prst="rect"><a:avLst/></a:prstGeom><a:noFill/></p:spPr>'
               '<p:txBody><a:bodyPr/><a:lstStyle/><a:p><a:r><a:rPr lang="en-US"/>'
               '<a:t>Mica sample presentation</a:t></a:r></a:p></p:txBody></p:sp>')
    empty = f'<p:cSld><p:spTree>{group}</p:spTree></p:cSld>'
    override = '<p:clrMapOvr><a:masterClrMapping/></p:clrMapOvr>'
    mapping = ('<p:clrMap bg1="lt1" tx1="dk1" bg2="lt2" tx2="dk2" accent1="accent1" '
               'accent2="accent2" accent3="accent3" accent4="accent4" accent5="accent5" '
               'accent6="accent6" hlink="hlink" folHlink="folHlink"/>')
    return opc(main, TYPES + ".presentationml.presentation.main+xml", {
        main: (f'<p:presentation {ns}><p:sldMasterIdLst><p:sldMasterId id="2147483648" r:id="rId1"/>'
               '</p:sldMasterIdLst><p:sldIdLst><p:sldId id="256" r:id="rId2"/></p:sldIdLst>'
               '<p:sldSz cx="9144000" cy="6858000"/><p:notesSz cx="6858000" cy="9144000"/>'
               '</p:presentation>'),
        "ppt/_rels/presentation.xml.rels": relationships(
            ("rId1", REL + "/slideMaster", "slideMasters/slideMaster1.xml"),
            ("rId2", REL + "/slide", "slides/slide1.xml")),
        slide: f'<p:sld {ns}><p:cSld><p:spTree>{group}{textbox}</p:spTree></p:cSld>{override}</p:sld>',
        "ppt/slides/_rels/slide1.xml.rels": relationships(
            ("rId1", REL + "/slideLayout", "../slideLayouts/slideLayout1.xml")),
        master: (f'<p:sldMaster {ns}>{empty}{mapping}<p:sldLayoutIdLst>'
                 '<p:sldLayoutId id="2147483649" r:id="rId1"/></p:sldLayoutIdLst></p:sldMaster>'),
        "ppt/slideMasters/_rels/slideMaster1.xml.rels": relationships(
            ("rId1", REL + "/slideLayout", "../slideLayouts/slideLayout1.xml"),
            ("rId2", REL + "/theme", "../theme/theme1.xml")),
        layout: f'<p:sldLayout {ns} type="blank">{empty}{override}</p:sldLayout>',
        "ppt/slideLayouts/_rels/slideLayout1.xml.rels": relationships(
            ("rId1", REL + "/slideMaster", "../slideMasters/slideMaster1.xml")),
        theme_path: theme()
    }, [(slide, TYPES + ".presentationml.slide+xml"),
        (master, TYPES + ".presentationml.slideMaster+xml"),
        (layout, TYPES + ".presentationml.slideLayout+xml"), (theme_path, TYPES + ".theme+xml")])


def pdf(title):
    # One genuine PDF page, independent xref offsets, embedded text and title.
    text = b"BT /F1 12 Tf 24 48 Td (Mica synthetic document) Tj ET"
    objects = [b"<< /Type /Catalog /Pages 2 0 R >>",
               b"<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
               b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 144 96] "
               b"/Resources << /Font << /F1 4 0 R >> >> /Contents 5 0 R >>",
               b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
               b"<< /Length " + str(len(text)).encode() + b" >>\nstream\n" + text + b"\nendstream",
               b"<< /Title (" + title + b") /Producer (Mica fixture) >>"]
    out = bytearray(b"%PDF-1.4\n%\xe2\xe3\xcf\xd3\n")
    offsets = []
    for i, object_ in enumerate(objects, 1):
        offsets.append(len(out))
        out.extend(f"{i} 0 obj\n".encode() + object_ + b"\nendobj\n")
    start = len(out)
    out.extend(f"xref\n0 {len(objects)+1}\n0000000000 65535 f \n".encode())
    for offset in offsets:
        out.extend(f"{offset:010d} 00000 n \n".encode())
    out.extend(f"trailer\n<< /Size {len(objects)+1} /Root 1 0 R /Info 6 0 R >>\n"
               f"startxref\n{start}\n%%EOF\n".encode())
    return bytes(out)


def fixtures():
    files = {f"images/{name}": b64decode(data) for name, data in IMAGES.items()}
    files.update({
        "images/元数据.png": with_metadata(raster(257, 129, 4, 7)),
        # Deliberately large, reproducibly profitable PNG and BMP recipes.
        "images/recipe.PNG": original_png(raster(517, 199, 4, 7), level=0),
        "images/bitmap.bmp": make_bmp(513, 129, 24),
        "images/alpha.BMP": make_bmp(517, -137, 32),
        "images/vector.svg": b'<svg xmlns="http://www.w3.org/2000/svg" width="8" height="6">'
                             b'<rect width="8" height="6" fill="#2468ac"/></svg>',
        "docs/report.pdf": pdf(b"First report"),
        "same-name/report.pdf": pdf(b"Different report"),
        "docs/project.docx": docx(),
        "docs/table.xlsx": xlsx(),
        "docs/slides.pptx": pptx(),
        "docs/notes.rtf": b"{\\rtf1\\ansi Synthetic note.}",
        "docs/报告.txt": "Mica · 照片与文档\n".encode("utf8"),
        "docs/table.csv": b"name,value\nfixture,42\n",
        "misc/settings.json": b'{"format":"Mica","preserve":true}\n',
        "misc/packed.zip": zip_bytes({"nested/data.txt": b"already compressed\n" * 37,
                                      "nested/report.pdf": pdf(b"Embedded PDF")}),
        "misc/already.gz": gzip.compress(b"already compressed\n" * 121, mtime=0),
        "misc/empty.bin": b"",
        "misc/opaque.png": b"Opaque bytes, not a PNG. Archiving must not try to reinterpret them.",
        "misc/mislabelled.jpg": pdf(b"Opaque despite extension"),
        "根文件": b"extensionless data\n",
    })
    return dict(sorted(files.items()))


def validate_fixture_structure(files):
    for name, contents in files.items():
        if name.endswith((".docx", ".pptx", ".xlsx", ".zip")):
            with ZipFile(BytesIO(contents)) as z:
                assert z.testzip() is None
                for member in z.namelist():
                    if member.endswith((".xml", ".rels")):
                        ElementTree.fromstring(z.read(member))
        elif name.endswith(".gz"):
            assert gzip.decompress(contents).startswith(b"already compressed")
        elif name.endswith(".pdf"):
            offset = int(contents.rsplit(b"startxref\n", 1)[1].splitlines()[0])
            assert contents[offset:offset+4] == b"xref"
        elif name.endswith(".svg"):
            ElementTree.fromstring(contents)
    assert files["docs/report.pdf"] != files["same-name/report.pdf"]


def run(cli, *args, ok=True, device=DEVICE, budget=1024):
    env = {**os.environ, "MICA_GPU": device, "SHPACK_PROGRESS": "1", BUDGET: str(budget)}
    command = [str(cli), *(str(a) for a in args)]
    p = subprocess.run(command, env=env, capture_output=True, timeout=180)
    assert p.returncode == (0 if ok else 1), (command, p.returncode, p.stderr.decode(errors="replace"))
    peak = limit = None
    if ok and args[0] in {"pack", "verify", "unpack"}:
        m = re.search(rb"(?:CUDA|Metal|CPU-only) [^\n]+?(\d+) / (\d+) B", p.stdout)
        assert m, p.stdout
        peak, limit = map(int, m.groups())
        assert 0 <= peak <= limit <= budget * (1 << 20)
        # Empty selections need not allocate GPU content buffers.
    events = [line.split(b"\t") for line in p.stderr.splitlines() if line.startswith(b"SHP_PROGRESS\t")]
    if events:
        vals = [int(row[1]) for row in events]
        assert vals == sorted(vals) and all(len(row) == 6 for row in events)
        assert vals[0] == 0 and (100 in vals) == ok
    return p.stdout, peak, limit


def file_digest(path):
    h = sha256()
    with path.open("rb") as f:
        while part := f.read(1 << 20):
            h.update(part)
    return path.stat().st_size, h.hexdigest()


def tree(root):
    files, dirs = {}, set()
    for path in root.rglob("*"):
        name = path.relative_to(root).as_posix()
        if path.is_file():
            if path.name.lower() != ".ds_store":
                files[name] = file_digest(path)
        elif path.is_dir():
            dirs.add(name)
    return files, dirs


def check_info(cli, archive, expected, dirs):
    payload, _, _ = run(cli, "info", archive, device="cpu")
    info = json.loads(payload)
    assert info["format"] == "GSA1" and info["packed"] == archive.stat().st_size
    assert info["original"] == sum(size for size, _ in expected.values())
    rows = {row["path"]: row for row in info["entries"]}
    assert len(rows) == len(info["entries"]) == len(expected) + len(dirs)
    assert {k for k, v in rows.items() if v["kind"] == "dir"} == dirs
    assert {k: (v["size"], v["sha256"]) for k, v in rows.items() if v["kind"] != "dir"} == expected
    assert all(v["stored"] >= 0 for v in rows.values())
    assert rows["images/recipe.PNG"]["kind"] == "GSC1-PNG"
    assert rows["images/bitmap.bmp"]["kind"] == "GSC1-BMP"
    assert rows["docs/report.pdf"]["kind"] in {"CPU-ZSTD","CPU-STORE","CPU-ZSTD+STORE"}
    for name in ("docs/project.docx","docs/table.xlsx","docs/slides.pptx"):
        assert rows[name]["kind"]=="CPU-STORE",rows[name]
    for name in ("images/photo.jpg", "images/progressive.jpeg"):
        assert rows[name]["kind"]=="CPU-STORE",rows[name]
    with archive.open("rb") as f:
        assert f.read(8) == b"GSA1\r\n\x1a\n"
        f.seek(-48, os.SEEK_END)
        tail = f.read(48)
        assert tail[-8:] == b"GSAEND1\n"
        index_len = unpack_from("<Q", tail)[0]
    assert sum(v["stored"] for v in rows.values()) == info["packed"] - 8 - 48 - index_len
    assert not rows["docs/报告.txt"]["mode"] & 0o222
    # CPU-only info/list have exactly the same inventory and stored accounting.
    listed, _, _ = run(cli, "list", "--tsv", archive, device="cpu")
    header, *lines = listed.decode("utf8").splitlines()
    assert list(map(int, header.split("\t"))) == [info["original"], info["packed"], len(rows)]
    assert len(lines) == len(rows)
    for line, row in zip(lines, info["entries"]):
        assert line.split("\t") == [str(row["size"]), str(row["stored"]), row["kind"],
                                    row.get("codec", ""), "0", "0", "0", row["path"]]
    return info


def corruptions(cli, root, archive, preset):
    data = archive.read_bytes()
    index_len = unpack_from("<Q", data, len(data)-48)[0]
    at = len(data) - 48 - index_len
    assert at > 8
    # Corrupt a payload byte, the independent index digest, and truncate the
    # trailer. Full verify and extraction must not publish partial data.
    for i, broken_data in enumerate((data[:8] + bytes([data[8] ^ 1]) + data[9:],
                                     data[:-40] + bytes([data[-40] ^ 1]) + data[-39:],
                                     data[:-17])):
        broken = root / f"{preset}-broken-{i}.gsa"
        failed = root / f"{preset}-failed-{i}"
        broken.write_bytes(broken_data)
        run(cli, "verify", broken, ok=False)
        run(cli, "unpack", broken, failed, ok=False)
        assert not failed.exists()
    assert not list(root.rglob(".shpack.*"))


def exercise(cli, root):
    files = fixtures()
    validate_fixture_structure(files)
    src = root / "mixed"
    for name, contents in files.items():
        path = src / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(contents)
    (src / "空目录").mkdir()
    (src / "docs/.DS_Store").write_bytes(b"ignored")
    readonly = src / "docs/报告.txt"
    readonly.chmod(0o444)
    # Make an existing archive of two ordinary documents, then include its
    # exact bytes inside the mixed archive.
    nested_source = root / "nested-source"
    nested_source.mkdir()
    (nested_source / "note.txt").write_bytes(b"nested archive content")
    (nested_source / "report.pdf").write_bytes(pdf(b"Nested archive member"))
    nested = src / "misc/nested.gsa"
    _,peak,limit=run(cli,"pack",PACK,nested,nested_source)
    assert peak==limit==0
    # More than 32 MiB crosses CPU ordinary batch boundaries.
    large = src / "misc/跨批.bin"
    with large.open("wb") as f:
        for i in range(33):
            f.write(bytes((i,)) * (1 << 20))
        f.write(b"\0end")
    expected, dirs = tree(src)
    reports = {}
    try:
        for preset, flags in (("default", ()), ("fast", ("--fast",))):
            archive = root / f"{preset}.gsa"
            out = root / f"{preset}-out"
            _, pack_peak, pack_limit = run(cli, "pack", PACK, *flags, "--jobs", "5", "--progress", archive, src)
            info = check_info(cli, archive, expected, dirs)
            assert info["blocks"] >= 4
            _, verify_peak, _ = run(cli, "verify", "--jobs", "2", archive)
            _, unpack_peak, _ = run(cli, "unpack", "--jobs", "5", archive, out)
            actual, folders = tree(out)
            assert actual == expected and folders == dirs
            assert not (out / "docs/.DS_Store").exists()
            assert not (out / "docs/报告.txt").stat().st_mode & stat.S_IWRITE
            run(cli, "verify", out / "misc/nested.gsa")
            for label, selector, keys, parents in (
                ("selected-pdf", "same-name/report.pdf", {"same-name/report.pdf"}, {"same-name"}),
                ("selected-docs", "docs/", {k for k in expected if k.startswith("docs/")}, {"docs"}),
                ("selected-empty-file", "misc/empty.bin", {"misc/empty.bin"}, {"misc"}),
                ("selected-empty-dir", "空目录", set(), {"空目录"}),
            ):
                selected = root / f"{preset}-{label}"
                _,peak,select_limit=run(cli, "unpack", archive, selected, selector)
                assert peak==select_limit==0
                assert tree(selected) == ({k: expected[k] for k in keys}, parents)
            missing = root / f"{preset}-missing"
            run(cli, "unpack", archive, missing, "does-not-exist", ok=False)
            assert not missing.exists()
            # Existing output errors must not alter the archive or outputs.
            before = file_digest(archive)
            run(cli, "pack", PACK, *flags, archive, src, ok=False)
            run(cli, "unpack", archive, out, ok=False)
            assert file_digest(archive) == before and tree(out) == (expected, dirs)
            corruptions(cli, root, archive, preset)
            reports[preset] = {"files": len(expected), "directories": len(dirs), "blocks": info["blocks"],
                               "original": info["original"], "packed": info["packed"],
                               "device_budget": pack_limit, "pack_peak": pack_peak,
                               "verify_peak": verify_peak, "unpack_peak": unpack_peak}
    finally:
        # Windows marks the extracted read-only file with a filesystem
        # attribute; restore writability so TemporaryDirectory can clean up.
        for path in root.rglob("报告.txt"):
            path.chmod(0o666)
    print("PASS GSA1 mixed documents and images: " + json.dumps(reports, sort_keys=True))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("shpack", type=Path, nargs="?")
    parser.add_argument("--work", type=Path)
    parser.add_argument("--fixtures-only", action="store_true",
                        help="validate portable, synthetic fixture structure without a GPU")
    args = parser.parse_args()
    if args.fixtures_only:
        files = fixtures()
        validate_fixture_structure(files)
        print(f"PASS {len(files)} mixed fixture files")
    else:
        if args.shpack is None:
            parser.error("Provide shpack or --fixtures-only.")
        with tempfile.TemporaryDirectory(prefix="mica-documents-", dir=args.work) as temp:
            exercise(args.shpack.resolve(strict=True), Path(temp))
