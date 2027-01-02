# Mica CLI

`mica` creates GSC1 images and GSA1 archives. Choose the output with its
extension. Reading uses the input signature, so renaming a file does not change
how it is decoded. Paths are UTF-8. Put options before positional arguments
and use `--` before a first path beginning with two hyphens.

```text
mica --version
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
* `--progress` shows progress on standard error for GSC1 and GSA1
  pack, unpack and verify, including GSC1 batch pack and unpack.
  Supply the flag at most once. A terminal shows the meter automatically. Use the flag to keep it
  when redirecting standard error.
* `inspect` and `list` do not select a backend or consult `MICA_GPU`.
  Use `--json` for machine-readable output. The default is readable text.
  Check the exit status before consuming output. Zero means success.
  Diagnostics go to standard error.

## Progress for scripts

Set `SHPACK_PROGRESS=1` to receive tab-separated records on standard
error. This works with or without `--progress`. Read only lines beginning
with `SHP_PROGRESS` followed by a tab. Preserve all six fields, including
an empty final field.

| Field | Meaning |
| --- | --- |
| 1 | `SHP_PROGRESS` |
| 2 | Whole-operation percentage from 0 to 100 |
| 3 | Units completed in the current phase |
| 4 | Total units for the phase, or zero if unknown |
| 5 | Stage or final status for display |
| 6 | Member name when available |

Split the record into six fields **before** unescaping fields 5 and 6.
Read escapes once from left to right. A literal backslash becomes `\\`.
Tab, carriage return and line feed become `\t`, `\r` and `\n`.
Other ASCII controls, DEL and the Unicode line breaks U+0085, U+2028
and U+2029 use `\uHHHH` with four uppercase hex digits. All other UTF-8
text is unchanged. This escaping applies only to machine progress output.
File names and C++ progress events keep their original text.

The CLI reports the same backend events available to GUI callers. Counts can change units at
phase boundaries. For example, GSC1 reads and writes count bytes, while
GSC1 batch encoding and decoding count files after each staged write
finishes. A job starts at 0 and reaches 100 only after success, including
publication for operations that write files. A failed or cancelled job
stays below 100. Use the exit code to check success, since invalid command
lines can fail before a job starts.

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
