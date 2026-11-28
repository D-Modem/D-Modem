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
- **Extended template (Amendment 2, 2003; 2018 edition):** with
  EXTTEMPLATE 1 (bit 4 of the generic region flags) and template 0, the
  template has 4 fixed pels and 12 AT pels (A1 to A12). The AT flags
  field then has 24 octets. (The text of the Recommendation says "a
  32-byte field", but it gives only bytes 0 to 23. The conformance data
  of Annex K has 24 octets.) Only generic region segments use it.
  Profile 0x00000008 requires it.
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
| Encoder | One page. The connected parts of the page are its symbols. Parts that are the same are one symbol. The dictionary is in the sequence of height, then width. Each stripe is a text region, or (`text` 0) a generic region. Huffman (profiles 1 and 2: standard tables, MMR collective bitmaps) or arithmetic (profile 3: generic template 2). Two stripes by default. A file (sequential) or embedded segments. `jbig2_encode_dict()` makes a dictionary of the symbols that are in two or more pages, and `jbig2_encode()` then refers to it. As options: lossy symbol coding, refinement, and halftone regions. Refer to "The encoder options" below. |
| Not implemented | The colour extension (Amendment 3, 2011; 2018 edition) |

## The encoder options

`Jbig2EncOptions` (`dsp/jbig2.h`) has these options for lossy coding,
refinement and halftone regions.

| Option | Value | Result |
|---|---|---|
| `lossy` | 1 | Symbols that are almost the same are one symbol. The page is lossy. |
| `match` | Pels a 1000 pels | The limit of the difference between two symbols that match. 0 sets the default (60). |
| `refine` | 1 | Symbol matching as for `lossy`. The text regions refine each symbol instance to its exact bitmap. The page is lossless. |
| `refine` | 2 | Symbol matching as for `lossy`. Each stripe is an intermediate text region. A generic refinement region then changes it to the exact stripe. The page is lossless. |
| `halftone` | 1 | The encoder finds the dithered areas and codes each area as a halftone region. |
| `halftone_areas` | Rectangles | The areas to code as halftone regions. If this list is not empty, the encoder does not find areas. |
| `cell` | 2 to 16 | The size of a halftone cell in pels. 0 sets the default (4). |

### Lossy symbol coding

This method is "pattern matching and substitution". The encoder
compares each new symbol with the symbols that it found before. Two
symbols match if these conditions are true:

- Their widths and their heights are different by 2 pels or less.
- Their weighted difference is not more than `match` pels a 1000 pels
  of the symbol. The encoder puts the centres of the two symbols on
  the same pel. Each pel that is different counts 1. Each of its 8
  neighbours that is also different adds 1. Thus, a group of different
  pels counts more than the same number of single pels. A group can
  change a character, but a single pel at an edge is usually noise.

The dictionary keeps the first symbol of each set of symbols that
match. The text region draws that symbol in the place of each symbol of
the set, with the two centres on the same pel. The page information
segment then tells that the page is not lossless.

If a shared dictionary (`dict`) is given, the encoder also compares the
symbols of the page with the symbols of the shared dictionary.

### Refinement

With `refine` 1, each text region has SBREFINE 1. A symbol instance
that is not the same as its dictionary symbol has RI 1. The encoder
gives RDW and RDH (the differences in size) and RDX and RDY as 0. The
refinement uses template 0 with the nominal AT pels. With Huffman
coding, RDW, RDH, RDX and RDY use table B.15, and RSIZE uses table
B.1. The refinement data then starts at the next octet boundary.

With `refine` 2, each stripe has two segments:

1. An intermediate text region (type 4) with the lossy symbols.
2. An immediate generic refinement region (type 42) that refers to
   the text region. It uses template 0 with the nominal AT pels, and TPGR.
   Its reference is the bitmap of the text region.

The page information segment then tells that the page can have
refinement regions and that it uses auxiliary buffers. The decoder does
not keep the symbol instances of intermediate text regions. Thus,
`instances` does not get them.

### Halftone regions

The encoder clears each halftone area before it finds the symbols.
Thus, symbols and generic regions do not include the pels of the area.
For each area, the encoder makes one pattern dictionary (type 16) and
one halftone region (type 22) in each stripe that the area is in.

- The grid starts at the top left pel of the area. Each cell is `cell`
  by `cell` pels. HRX is 256 × `cell` and HRY is 0. Thus, the grid is
  not rotated.
- If the area has 256 different cells or fewer, each different cell is
  a pattern. The patterns are in the sequence of their black pels. The
  area is then lossless.
- If the area has more than 256 different cells, the gray level of each
  cell is its number of black pels. The pattern of level g has the
  first g pels of an ordered dither (a Bayer matrix). Each cell keeps
  its number of black pels, but the pels can move. The area is then
  lossy.
- The gray-scale image is a set of bitplanes with Gray code (C.5).
  With Huffman coding, each bitplane and the pattern dictionary use MMR
  with an EOFB. With arithmetic coding, they use template 0 and the
  AT pels of the Recommendation.
- If an area goes across a stripe boundary, each stripe has its own
  halftone region. Its grid starts above the region if the first cell
  row starts in the stripe above (HGY is then negative).

`jbig2_find_halftone()` finds the halftone areas. It divides the page
into tiles of 32 pels (a multiple of `cell`). A tile is halftone if
these conditions are true:

- Between 3% and 97% of its pels are black.
- The number of isolated pels and of 2 by 2 checker patterns is 4% of
  its pels or more. Dithered images have many of these, but text and
  line art do not.

Each group of 4 tiles or more (4-connected) becomes a rectangle. The
encoder joins rectangles that overlap.

### Typical prediction in refinement regions

With `refine` 2, the generic refinement regions use TPGR. In the text
regions, the Recommendation does not permit TPGR.

The SLTP decision of each row uses the context of Figure 14 (template
0) or Figure 15 (template 1) of 6.3.5.6. In that context, only the
reference pel at the current pel is 1. The context bits of D-Modem put
that pel at bit 8 (template 0, context 0x0100) or at bit 7 (template 1,
context 0x0080). jbig2dec 0.20 uses 0x0100 for template 0, which is the
same pel. For template 1, jbig2dec 0.20 uses 0x0040, which is not the
pel of Figure 15.

### Decoders outside D-Modem

jbig2dec 0.20 decodes all the encoder modes, except one: Huffman text
regions with refinement (`huffman` 1 with `refine` 1). jbig2dec 0.20
decodes that refinement data from the start of the segment data, and
not from the octet after RSIZE. The decoder of D-Modem follows 6.4.11
of the Recommendation. For a page that other decoders must decode, use
`refine` 2 with Huffman coding.

## The tests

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
- Lossy symbol coding on a page of noisy glyphs. The page is less than
  half the size of the lossless page. The decoded page is the symbol
  instances that the encoder gives, and it is near the original page.
  A page without noise stays exact. Refinement (`refine` 1 and 2)
  gives the exact page, with Huffman and arithmetic coding
  (`Jbig2.LossySymbols`).
- Halftone regions. `jbig2_find_halftone()` finds a dithered gray ramp
  and does not find text. An ordered dither is lossless and is smaller
  than symbol coding. A random dither keeps the black pels of each
  cell, and the page outside the area does not change. Areas that go
  past the page are clipped (`Jbig2.Halftone`).

- The extended generic template, against template 0 with the same
  pels (`Jbig2.ExtendedTemplate`).
- Streams of the sample software of Annex K: export runs that are not
  valid, and a text region with no referred-to dictionary
  (`Jbig2.SampleSoftwareFaults`).

The encoder output also decodes with jbig2dec 0.20 (a check outside the
tests), with the exception that "Decoders outside D-Modem" gives.

## The conformance data of Annex K

The 2018 edition has conformance data (Annex K): 10 code streams and
the bitmaps that they must decode to. ITU does not permit us to copy
them into the repository. Thus, the tests do not use them. This table
gives the result of a check outside the tests (2026-11).

| Stream | Item | Result |
|---|---|---|
| F01_200_TT9 | Generic region, MMR | Exact |
| F01_200_TT10 | Generic region, arithmetic | Exact |
| codeStreamTest1_TT3 | Arithmetic coding | Exact |
| codeStreamTest1_TT4 | Generic region, template 1 | Exact |
| codeStreamTest1_TT7 | Extended generic template | Exact |
| codeStreamTest1_TT1 | Pages, Huffman coding | Does not decode |
| codeStreamTest1_TT2 | Huffman coding | Does not decode |
| codeStreamTest1_TT5 | Symbol dictionary refinement | Does not decode |
| codeStreamTest2_TT6 | Text region refinement | Does not decode |
| codeStreamTest3_TT8 | Colour text region | Not implemented |

The streams come from the sample software of Annex K. That software
does not follow the Recommendation in these items:

- The arithmetic symbol dictionaries export two runs of 0 only. The
  runs must add up to all the symbols (6.5.10). jbig2dec 0.20 reads
  4294967285 symbols from a dictionary of 3 symbols.
- The text regions do not refer to their symbol dictionaries (7.2.5).
- The Huffman symbol dictionaries code each symbol with its own MMR
  data. 6.5.9 requires one collective bitmap for each height class.
- A text region with refinement does not code CURT (IAIT) when
  SBSTRIPS is more than 1. 6.4.5 requires it.
- The refinement dictionary of TT5 does not refer to the dictionary
  that has its reference symbols.

The sample decoder has the same faults, so the streams decode with it.
The decoder of D-Modem accepts the first two faults, because they do not
make a valid stream ambiguous:

- If the export runs are not valid, the dictionary exports all its
  symbols.
- If a text region refers to no segments and does not decode, the
  decoder decodes it again with the symbol dictionaries that came
  before it (of its page or of no page).

The decoder does not accept the other three faults. To accept them,
it would have to guess, and a guess can change the decoding of a valid
stream. jbig2dec 0.20 decodes none of the 8 small streams correctly.

## Corrections (2026-11)

| Error | Correction |
|---|---|
| D-Modem had no JBIG2 coder. A T.44 page in mode 4, which has JBIG2 masks, gave no image. | `dsp/jbig2.cpp` decodes JBIG2 and encodes the T.89 profiles. T.44 mode 4 uses it. |

The tests `Jbig2.AnnexH` and `T44.Mode4HandWritten` check this
correction.

| Error | Correction |
|---|---|
| The encoder was lossless only. It did not merge symbols that are almost the same, and it did not make refinement or halftone regions. | The options `lossy`, `match`, `refine`, `halftone`, `halftone_areas` and `cell` add these items. |

The tests `Jbig2.LossySymbols` and `Jbig2.Halftone` check this
correction.

| Error | Correction |
|---|---|
| The decoder decoded the SLTP decisions of TPGR with context 0x0010 (template 0) or 0x0008 (template 1). Those contexts are not the contexts of Figures 14 and 15. A refinement region with TPGR from a different encoder did not decode correctly. | The decoder uses 0x0100 and 0x0080. The encoder now uses TPGR in the refinement regions of `refine` 2. |

The test `Jbig2.RefinementTpgrContext` checks this correction.

| Error | Correction |
|---|---|
| The decoder did not read the extended generic template (EXTTEMPLATE) of Amendment 2. A generic region with it did not decode. | The decoder reads the 12 AT pels and uses the extended template. |
| The decoder stopped at the streams of the Annex K sample software: export runs that are not valid, and text regions with no referred-to dictionary. | The decoder accepts these two faults. Refer to "The conformance data of Annex K". |

The tests `Jbig2.ExtendedTemplate` and `Jbig2.SampleSoftwareFaults`
check these corrections.
