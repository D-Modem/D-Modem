# T.88: technical details

This page gives the technical details of T.88 (JBIG2) and of the T.89
fax profiles. For the summary, refer to [T.88](t88.md).

## The segment header (7.2)

All numbers are big-endian.

| Field | Octets | Value |
|---|---|---|
| Segment number | 4 | The number of the segment. Numbers increase in the data. |
| Flags | 1 | Bits 0 to 5: the segment type. Bit 6: the page association is 4 octets. Bit 7: deferred non-retain. |
| Referred-to segments | 1 or more | The count (bits 5 to 7, or 7 and a 4-octet form for more than 4), the retain bits, then the number of each segment that this segment uses (1, 2 or 4 octets, by the segment number) |
| Page association | 1 or 4 | The page of the segment. 0 tells that the segment is not of a page (for example, a shared dictionary). |
| Data length | 4 | The octets of the segment data. 0xFFFFFFFF tells that the length is unknown. Only an immediate generic region can have an unknown length. Its end is then found from its data. |

## The segment types (7.3)

| Type | Segment |
|---|---|
| 0 | Symbol dictionary |
| 4, 6, 7 | Text region: intermediate, immediate, immediate lossless |
| 16 | Pattern dictionary |
| 20, 22, 23 | Halftone region |
| 36, 38, 39 | Generic region |
| 40, 42, 43 | Generic refinement region |
| 48 | Page information: width, height (0xFFFFFFFF: unknown), resolution, flags, striping |
| 49, 50, 51 | End of page, end of stripe, end of file |
| 52 | Profiles |
| 53 | Tables (a custom Huffman table) |
| 62 | Extension |

A region segment gives the size, position and combination operator
(OR, AND, XOR, XNOR or REPLACE) of its region on the page. An
intermediate region goes to an auxiliary buffer. A refinement region
can then refine it.

## The coders

- **The MQ coder (Annex E):** an adaptive binary arithmetic coder. Each
  decision has a context, from the pels of a template near the pel.
  The integer coders (Annex A) and the symbol ID coder use the same
  coder with their own contexts.
- **Generic templates (6.2):** templates 0 to 3, with 16, 13, 10 or 10
  pels. Adaptive (AT) pels can move. Typical prediction (TPGD) codes a
  row that is the same as the row above it with one decision.
- **Refinement templates (6.3):** pels of the reference bitmap and of
  the new bitmap. Typical prediction (TPGR) is an option.
- **MMR (T.6):** for generic regions and for the collective bitmap of a
  height class in a Huffman symbol dictionary.
- **Huffman tables (Annex B):** the standard tables B.1 to B.15, or a
  custom table from a tables segment. A Huffman text region codes its
  symbol IDs with a table that the region data gives (7.4.3.1.7).

## The organisations (Annex D)

| Organisation | Data |
|---|---|
| Sequential (D.1) | The file header, then each segment header with its data |
| Random-access (D.2) | The file header, all segment headers, then all segment data. An end of file segment is necessary. |
| Embedded (D.3) | The segments only, in a different format (for example, a T.44 layer) |

The file header (D.4) is an 8-octet ID string (0x97 "JB2" 0x0D 0x0A
0x1A 0x0A), a flags octet (bit 0: sequential, bit 1: the number of
pages is unknown) and, if it is known, the number of pages (4 octets).

## The fax profiles (T.89)

| Profile | Coding |
|---|---|
| 1 (BASE) | Huffman codes for numbers (the first standard table of each choice only), MMR for bitmaps. Symbol coding. No refinement. |
| 2 (Upper Huffman) | Profile 1, with all the standard tables of each choice, and halftone regions. It is necessary for T.44 colour tags. |
| 3 (Lower arithmetic) | The MQ coder for numbers and bitmaps: a template of 10 pels, one AT pel at its nominal location or in the same row. Symbol coding. No refinement. |
| 4 and 5 | Arithmetic (4) or both coders (5), with refinement and lossless coding |

A fax page has two stripes or more, with an end of stripe segment
after each stripe.

## T.88 in D-Modem

| Item | D-Modem |
|---|---|
| Decoder (`dsp/jbig2.cpp`) | All the segment types of the table above. All the region coders (generic, refinement, text, symbol dictionary with refinement and aggregation, pattern dictionary, halftone), the standard and custom Huffman tables, the export flags of dictionaries, the combination operators, and pages of unknown height in stripes. The three organisations. Each call to `Jbig2Decoder::decode()` can give more segments, so a shared dictionary can come first. The decoder keeps the symbol instances of the text regions, for T.44 colour tags. Limits: 64 Mpel a bitmap, 1048576 symbols, 4194304 symbol instances. |
| Encoder | One page. The connected parts of the page are its symbols. Parts that are the same are one symbol. The dictionary is in the sequence of height, then width. Each stripe is a text region, or (`text` 0) a generic region. Huffman (profiles 1 and 2: standard tables, MMR collective bitmaps) or arithmetic (profile 3: generic template 2). Two stripes by default. A file (sequential) or embedded segments. `jbig2_encode_dict()` makes a dictionary of the symbols that are in two or more pages, and `jbig2_encode()` then refers to it. |
| Not implemented | Lossy coding in the encoder (symbols that are almost the same), refinement and halftone regions in the encoder, the colour extension of the 2018 edition |

The tests `Jbig2.*` (`dsp/test/jbig2_test.cpp`) check these items:

- The test data stream of Annex H.2: its three pages decode to the
  bitmaps of the Recommendation (`Jbig2.AnnexH`). The MQ coder gives
  the octets of the H.2 example (`Jbig2.MqAnnexH2`).
- The codes of the standard Huffman tables, and the symbol ID table
  (`Jbig2.HuffmanTables`, `Jbig2.SymbolIdTable`).
- MMR rows (`Jbig2.MmrRows`).
- The round trip of the encoder in each mode. Text coding is smaller
  than generic coding (`Jbig2.EncoderRoundTrip`, `Jbig2.EncoderEdges`).
- The random-access organisation, a page of unknown height, and one
  segment for each call (`Jbig2.Organisations`).
- Data that is cut short or changed at random (`Jbig2.NotValid`).
- A dictionary that pages share (`Jbig2.SharedDictionary`).

The encoder output also decodes with jbig2dec 0.20 (a check outside the
tests).

## Corrections (2026-11)

| Error | Correction |
|---|---|
| D-Modem had no JBIG2 coder. A T.44 page in mode 4, which has JBIG2 masks, gave no image. | `dsp/jbig2.cpp` decodes JBIG2 and encodes the T.89 profiles. T.44 mode 4 uses it. |

The tests `Jbig2.AnnexH` and `T44.Mode4HandWritten` check this
correction.
