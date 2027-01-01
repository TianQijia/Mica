# Mica CLI

`mica` creates GSC1 images and GSA1 archives. Choose the output with its
extension. Reading uses the input signature, so renaming a file does not change
how it is decoded. Paths are UTF-8. Put options before positional arguments
and use `--` before a first path beginning with two hyphens.

```text
mica inspect [--json] FILE
mica list [--json] ARCHIVE
mica pack [options] OUT.gsc IMAGE
mica pack [options] OUT.gsa PATH...
mica pack [options] --batch NEWDIR INPUTDIR
mica unpack [options] FILE.gsc NEWIMAGE
mica unpack [options] ARCHIVE.gsa NEWDIR [MEMBER...]
mica unpack [options] --batch INPUTDIR NEWDIR
mica verify [options] FILE
mica devices [--backend auto|cpu|metal|cuda]
```

## Everyday use

```sh
mica pack portrait.gsc portrait.png
mica inspect --json portrait.gsc
mica unpack portrait.gsc copy.png
mica pack --jobs 4 collection.gsa photos/
mica list --json collection.gsa
mica unpack collection.gsa chosen/ album/ cover.jpg notes/a.txt
mica verify collection.gsa
```

A single directory input contributes its contents. With several inputs each
contributes its own name. A GSA member is a case-sensitive relative path from
the listing. Directory selections include their descendants. Repeated names
and overlapping selections select an entry once. Omitting members selects
everything. Invalid or missing names fail the entire operation before any
output is staged. Each selected file is checked against its SHA-256 before
publication. Selective unpack does not check unrelated batches.

GSC1 preserves the original image bytes by default. The explicit `--pixels`
option accepts PNG and keeps the image pixels, with PNG output on unpack.
`--batch` processes a directory of supported images or GSC files recursively.
Choose a new output path. Existing files and directories are never replaced.

## Options

* `--backend auto|cpu|metal|cuda` controls pack, unpack, verify and devices.
  The aliases `--cpu`, `--metal` and `--cuda` select the respective backend.
  An explicit option overrides `MICA_GPU`. Auto selection can use SPD2 CPU
  when a device is unavailable. Errors while decoding or verifying fail the
  command. The devices command prints JSON and checks device readiness.
* `--jobs N` sets a budget of 1 to 8 jobs for GSC1 and GSA1.
* `--fast` shortens packing trials. GSA1 packing also supports
  `--cpu-jpeg` for CPU JPEG recipes, mutually exclusive with `--fast`.
  GSA1 pack, unpack and verify accept `--progress`.
* `inspect` and `list` do not select a backend or consult `MICA_GPU`.
  Use `--json` for machine-readable output. The default is readable text.
  Check the exit status before consuming output. Zero means success.
  Diagnostics go to standard error.

## Metadata and verification

GSC1 inspection reads only the 44-byte raster header or 68-byte source
header and checks it against the file length. JSON includes `version: 1`,
`format: "GSC1"`, `contentVerified: false`, `record`, `method`, `headerBytes`,
`original`, `packed`, `payload`, `width`, `height`, `extension` and `sha256`.
Unknown fields use JSON null. IMG1 carries no dimensions. FRAME records have
a raster mode in `method`, a decoded byte count in `original` and no original
digest. A digest from a header is only a declaration.

GSA1 inspect and list check the index and read the batch directories and
source headers needed to describe the entries. Both return the same JSON
structure with `version: 1`, `format: "GSA1"`, `contentVerified: false`,
`indexSha256`, `original`, `packed`, `blocks`, `storedAccounting` and `entries`.
Entry paths and kinds follow `shpack info`. A shared batch can have
proportional stored sizes. Use `verify` for full content validation.

## Compatibility

`mica` can inspect, verify and unpack older SHC images and SHPACK1 archives,
and list SHPACK1 archives. SHC extracts to PNG. SHPACK1 accepts at most one
member or directory for selective unpack. The original `shc` and `shpack`
commands remain available with their existing argument order. For GSA1,
`shpack unpack IN.gsa NEWDIR [MEMBER...]` also accepts multiple selections.
