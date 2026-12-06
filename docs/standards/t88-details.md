# T.88: technical details

This page gives the technical details of T.88 (JBIG2) and of the T.89
fax profiles. For the summary, refer to [T.88](t88.md).

## The segment header – §7.2

All numbers are big-endian.

| Field | Octets | Value |
|---|---|---|
| Segment number | 4 | The number of the segment. Numbers increase in the data. |
| Flags | 1 | Bits 0 to 5: the segment type. Bit 6: the page association is 4 octets. Bit 7: deferred non-retain. |
| Referred-to segments | 1 or more | The count (bits 5 to 7, or 7 and a 4-octet form for more than 4), the retain bits, then the number of each segment that this segment uses (1, 2 or 4 octets, by the segment number) |
| Page association | 1 or 4 | The page of the segment. 0 tells that the segment is not of a page (for example, a shared dictionary). |
| Data length | 4 | The octets of the segment data. 0xFFFFFFFF tells that the length is unknown. Only an immediate generic region can have an unknown length. Its end is then found from its data. |

## The segment types – §7.3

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
| 54 | Colour palette (Amendment 3) |
| 62 | Extension |

A region segment gives the size, position and combination operator
(OR, AND, XOR, XNOR or REPLACE) of its region on the page. An
intermediate region goes to an auxiliary buffer. A refinement region
can then refine it.

## The coders

- **The MQ coder (Annex E):** an adaptive binary arithmetic coder. Each
  decision has a context, from the pels of a template near the pel.
  The integer coders (Annex A) and the symbol ID coder use the same
  coder with their own contexts. FLUSH (E.2.9) ends the data with
  0xFF. The encoder writes no marker octet (0xAC) after it, as the
  sample software of Annex K does. A segment does not need the marker,
  because its data length is known. (The test sequence of H.2 has the
  marker. `jbig2_mq_encode()` writes it for that test.)
- **Generic templates (§6.2):** templates 0 to 3, with 16, 13, 10 or 10
  pels. Adaptive (AT) pels can move. Typical prediction (TPGD) codes a
  row that is the same as the row above it with one decision.
- **Extended template (Amendment 2, 2003; 2018 edition):** with
  EXTTEMPLATE 1 (bit 4 of the generic region flags) and template 0, the
  template has 4 fixed pels and 12 AT pels (A1 to A12). The AT flags
  field then has 24 octets. (The text of the Recommendation says "a
  32-byte field", but it gives only bytes 0 to 23. The conformance data
  of Annex K has 24 octets.) Only generic region segments use it.
  Profile 0x00000008 requires it.
- **Colour extension (Amendment 3, 2011; 2018 edition):** refer to
  "The colour extension" below.
- **Refinement templates (§6.3):** pels of the reference bitmap and of
  the new bitmap. Typical prediction (TPGR) is an option.
- **MMR (T.6):** for generic regions and for the collective bitmap of a
  height class in a Huffman symbol dictionary.
- **Huffman tables (Annex B):** the standard tables B.1 to B.15, or a
  custom table from a tables segment. A Huffman text region codes its
  symbol IDs with a table that the region data gives (§7.4.3.1.7).

## The colour extension (Amendment 3)

Amendment 3 gives a colour to the pels of value 1 of text regions and
generic regions. The other region types do not have colour.

| Item | Location | Function |
|---|---|---|
| COLEXTFLAG | Bit 3 of the region segment flags (§7.4.1.5) | 1: the region is coloured. Its pels of value 0 are transparent. The external combination operator must be REPLACE. |
| Page flag, bit 7 | Page segment flags (§7.4.8.5) | 1: the page can have coloured regions. The page background is then transparent. |
| File header, bit 3 | File header flags (D.4.2) | 1: the file has one or more coloured regions. |
| Colour palette segment | Type 54 (§7.4.16) | Flags (bit 0: one more flags octet follows; bits 1 to 4: RGB, sRGB or Adobe RGB), CPNCOMP (components), CPCOMPLEN (1, 2 or 4 octets), CPNVALS (4 octets), then the colour values. It refers to no segments. |
| GBCOLS, SBCOLS | 6.2.7, 6.4.12 | The colours of a region: the 32 default colours (CPDEFCOLS, Table 30), then the colours of the colour palette segments that the region refers to. The index of a colour is its colour palette ID. |
| GBFGCOLID | The last 4 octets of a coloured generic region | The colour palette ID of all the pels of value 1. |
| Colour section | The end of a coloured text region (§6.4.12) | T.45 data with the colour palette ID of each symbol instance (NCOMP 1, COMPLEN 1, NVALS = SBNUMINSTANCES), then SBCOLSECTSIZE (4 octets: the size of the section, with this field). |

The decoder of D-Modem:

- Keeps the colour of each pel that a coloured region draws in
  `Jbig2Page::colour` (0xRRGGBB, or `JBIG2_NO_COLOUR`). A coloured
  region also sets its pels of value 1 to 1 in `Jbig2Page::bitmap`.
- Gives each symbol instance of a coloured text region its colour
  (`Jbig2Instance::colour`).
- Sets `Jbig2Page::coloured` from bit 7 of the page flags.
- Uses the most significant octet of each component. One component is
  a gray level. Three components or more are R, G and B. The decoder
  does not convert between the colour spaces.
- Does not keep the colour of an intermediate text region.
- `jbig2_page_rgb()` gives the page as RGB: the colour of each coloured
  pel, black for the other pels of value 1, and white for the other
  pels of value 0.

The encoder makes a coloured page if `colour` has the colour of each
pel. Refer to "The encoder options" below.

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
| Decoder (`dsp/jbig2.cpp`) | All the segment types of the table above. All the region coders (generic, refinement, text, symbol dictionary with refinement and aggregation, pattern dictionary, halftone), the standard and custom Huffman tables, the export flags of dictionaries, the combination operators, and pages of unknown height in stripes. The three organisations. The extended generic template (Amendment 2) and the colour extension (Amendment 3). Each call to `Jbig2Decoder::decode()` can give more segments, so a shared dictionary can come first. The decoder keeps the symbol instances of the text regions, for T.44 colour tags. Limits: 64 Mpel a bitmap, 1048576 symbols, 4194304 symbol instances. |
| Encoder | One page. The connected parts of the page are its symbols. Parts that are the same are one symbol. The dictionary is in the sequence of height, then width. Each stripe is a text region, or (`text` 0) a generic region. Huffman (profiles 1 and 2: standard tables, MMR collective bitmaps) or arithmetic (profile 3: generic template 2). Two stripes by default. A file (sequential) or embedded segments. `jbig2_encode_dict()` makes a dictionary of the symbols that are in two or more pages, and `jbig2_encode()` then refers to it. As options: lossy symbol coding, refinement, halftone regions, the extended generic template and coloured pages. Refer to "The encoder options" below. |

## The encoder options

`Jbig2EncOptions` (`dsp/jbig2.h`) has these options for lossy coding,
refinement, halftone regions and the amendments.

| Option | Value | Result |
|---|---|---|
| `lossy` | 1 | Symbols that are almost the same are one symbol. The page is lossy. |
| `match` | Pels a 1000 pels | The limit of the difference between two symbols that match. 0 sets the default (60). |
| `refine` | 1 | Symbol matching as for `lossy`. The text regions refine each symbol instance to its exact bitmap. The page is lossless. |
| `refine` | 2 | Symbol matching as for `lossy`. Each stripe is an intermediate text region. A generic refinement region then changes it to the exact stripe. The page is lossless. |
| `halftone` | 1 | The encoder finds the dithered areas and codes each area as a halftone region. |
| `halftone_areas` | Rectangles | The areas to code as halftone regions. If this list is not empty, the encoder does not find areas. |
| `cell` | 2 to 16 | The size of a halftone cell in pels. 0 sets the default (4). |
| `ext_template` | 1 | The arithmetic generic regions use the extended template (Amendment 2) with the nominal AT pels of Table 5. 0 sets GBTEMPLATE 2. |
| `colour` | The colour of each pel | A coloured page (Amendment 3). Refer to "Coloured pages" below. |

### In T.44 fax pages

T.44 mode 4 (`dsp/t44.cpp`) uses these options for its masks when
`T44Options::jbig2` (or `mrc_jbig2` of `t30_config`) has them:

| Bit | Options of the JBIG2 encoder |
|---|---|
| `T44_JBIG2_MATCH` | `lossy` 1, and `match` from `T44Options::jbig2_match` |
| `T44_JBIG2_REFINE` | `refine` 1 |
| `T44_JBIG2_HALFTONE` | `halftone_areas` from `jbig2_find_halftone()` with cells of 4 pels, for each stripe |

The masks use Huffman coding (T.89 profiles 1 and 2) and the shared
dictionary of the page. Refer to "Lossy JBIG2 masks" in
[T.44: technical details](t44-details.md).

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

Amendment 1 (06/2003) gives informative guidance for encoders. It
recommends a weighted XOR comparison of this type for pattern
matching. It does not change the bitstream, so the decoder does not
change for it.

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

### Coloured pages

With `colour`, each text region and each generic region is coloured
(COLEXTFLAG 1, REPLACE):

- A connected part with one colour is a symbol instance of that
  colour. The colour section of its text region gives the colour.
- The pels of a part with more than one colour go to generic regions.
  Each stripe has one coloured generic region for each of these
  colours.
- With `text` 0, all the pels go to coloured generic regions.
- A colour that is not in the default set goes in one colour palette
  segment (RGB, 1 octet a component). The regions refer to it. The
  limit is 224 such colours, because a colour palette ID in the colour
  section has 1 octet.
- The page flags have bit 7 set, and the file header flags have bit 3
  set.
- `colour` is not permitted with `refine` 2 or with halftone regions,
  because generic refinement regions and halftone regions have no
  colour. `jbig2_encode()` then returns -1.

### Decoders outside D-Modem

jbig2dec 0.20 decodes all the encoder modes, except one: Huffman text
regions with refinement (`huffman` 1 with `refine` 1). jbig2dec 0.20
decodes that refinement data from the start of the segment data, and
not from the octet after RSIZE. The decoder of D-Modem follows 6.4.11
of the Recommendation. For a page that other decoders must decode, use
`refine` 2 with Huffman coding.

jbig2dec 0.20 does not decode the extended template (`ext_template`):
it gives a page that is not correct, with no error. It stops at
coloured pages (`colour`), because it does not have the colour
extension.

The corpus of D-Modem shows these other faults of jbig2dec 0.20 (from
its source code):

- A generic refinement region that refers to no region refines the
  page from its top left corner, and not from the position of the
  region (§7.4.7.5). The page of T04 is then not correct below row 48.
- An aggregation in a symbol dictionary (SDREFAGG 1) does not get the
  RAT pels of the dictionary (Table 17). jbig2dec stops at T03, because
  the RAT pels that it uses are not in the field.
- With TPGR and GRTEMPLATE 1, jbig2dec decodes SLTP with the context of
  the reference pel to the right of the current pel. Figure 15 gives
  the reference pel at the current pel. The corpus does not use this
  combination.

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
  (`Jbig2.SampleSoftwareFaults`). A colour section with RGB values
  (`Jbig2.SampleSoftwareColour`). A Huffman dictionary with MMR data
  for each symbol, and a Huffman text region with the symbol ID codes
  and the T values of the sample software
  (`Jbig2.SampleSoftwareHuffman`).
- The extended template in the encoder (`Jbig2.EncoderExtendedTemplate`).
- The recoder (`jbig2_recode()`, refer to "The encoder and the
  reference streams"). The data stream of H.1 recodes to the same
  octets (`Jbig2.RecodeAnnexH`). The output of the encoder recodes to
  the same octets with each option (`Jbig2.RecodeEncoderOutput`). The
  sample-software streams of the tests also recode to the same octets.
- The conformance streams of Annex K (`Jbig2.ConformanceStreams`). The
  test runs only if the environment variable `DMODEM_T88_CONFORMANCE`
  is the directory of the streams. Each stream must decode and recode
  to the same octets.
- Coloured pages: the round trip of the encoder with Huffman and
  arithmetic coding, text and generic regions, and refinement. Each
  pel of value 1 has its colour, and each symbol instance has the
  colour of its part (`Jbig2.ColourRoundTrip`). Colour palette
  segments with 1 and 3 components of 1 and 2 octets, the palette IDs
  of the default colours and of the palettes, and an ID that is not in
  GBCOLS (`Jbig2.ColourPalette`).

- The corpus of D-Modem (the ctest `jbig2_corpus`, refer to "The
  corpus of D-Modem").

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
| codeStreamTest1_TT1 | Three pages, Huffman coding, a dictionary of no page | Exact (3 pages) |
| codeStreamTest1_TT2 | Huffman coding | Exact |
| codeStreamTest1_TT3 | Arithmetic coding | Exact |
| codeStreamTest1_TT4 | Generic region, template 1 | Exact |
| codeStreamTest1_TT5 | Symbol dictionary refinement | Exact |
| codeStreamTest1_TT7 | Extended generic template | Exact |
| codeStreamTest2_TT6 | Text region refinement | Exact |
| codeStreamTest3_TT8 | Colour text region | Exact (RGB) |

The reference bitmaps are the same as the source images of the
streams. The sample decoder of Annex K also decodes all the streams to
their reference bitmaps (a check outside the tests).

### The sample software

The streams come from the sample software of Annex K. That software
does not follow the Recommendation in these items:

- The arithmetic symbol dictionaries export two runs of 0 only. The
  runs must add up to all the symbols (§6.5.10). jbig2dec 0.20 reads
  4294967285 symbols from a dictionary of 3 symbols.
- The text regions do not refer to their symbol dictionaries (§7.2.5).
  The refinement dictionary of TT5 does not refer to the dictionary
  that has its reference symbols. The sample decoder uses one list of
  symbols: the new symbols of all the dictionaries, in their order. A
  dictionary of no page starts a new list.
- The Huffman symbol dictionaries code each symbol with its own MMR
  data (with an EOFB, to an octet boundary). 6.5.9 requires one
  collective bitmap for each height class.
- The symbol ID codes of a Huffman text region are not the codes of
  7.4.3.1.7. The run codes go up by one in each length, and double one
  time only from one length to the next length that is used (B.3
  doubles them one time for each length). The run code of each symbol
  is its code length, with no repeat codes. The code of a symbol is
  the run code of its length, then a count of the earlier symbols of
  that length, in that number of bits.
- A text region with refinement does not code CURT (IAIT) when
  SBSTRIPS is more than 1. 6.4.5 requires it.
- The T value of a symbol instance is CURT + SBSTRIPS (Huffman
  coding, or arithmetic coding with IAIT) or 0 (arithmetic coding
  without IAIT). 6.4.5 requires STRIPT + CURT.
- Only the first instance of a text region has a first S value
  (IAFS). The first instance of each next strip has a DS value
  (IADS), from the last instance of the strip before it.
- A symbol dictionary with refinement and aggregation has a different
  syntax. Each height class has a width (IADW) and a count (IAAI) of
  refinements, then (if symbols are left) one more width and an
  aggregation. There is no OOB at the end of a height class. The IAID
  codes have log2(SDNUMEXSYMS) bits.
- Refinement template 0 uses the reference row above the pel in the
  place of the reference row below it (Figure 12).
- The colour section of TT8 has the RGB value of each instance (NCOMP
  3). 6.4.12.2 requires the colour palette IDs (NCOMP 1).
- The coloured text region of TT8 has the operator OR. Amendment 3
  requires REPLACE.
- On a coloured page, the sample decoder does not draw the generic
  regions that are not coloured. The generic region of TT8 then has no
  effect on the page.

### How the decoder decodes these streams

The decoder of D-Modem decodes each segment as the Recommendation
tells. It decodes a segment as the sample decoder does only if the
segment does not decode, or if its data does not have the length that
it must have:

1. If the export runs of a dictionary are not valid, the dictionary
   exports all its symbols.
2. If a text region refers to no segments and does not decode, the
   decoder decodes it again with the symbol dictionaries that came
   before it (of its page or of no page).
3. If a symbol dictionary does not decode, or its Huffman data does
   not end at the end of the segment data, or a collective MMR bitmap
   is not BMSIZE octets long, the decoder decodes it again as the
   sample decoder does. If it refers to no dictionary, its input
   symbols are the list of the sample decoder.
4. If a text region still does not decode, or its Huffman data does
   not end at the end of the segment data, the decoder decodes it
   again as the sample decoder does, with the list of the sample
   decoder.
5. If the decode of step 3 or 4 is not possible, the decoder keeps
   the result of the Recommendation (if there is one).
6. After a segment that decoded only as the sample decoder does, a
   text region with no referred-to segments goes directly to step 4,
   and the generic regions that are not coloured on a coloured page
   are not drawn.
7. A colour section with 3 components or more gives the RGB colours
   of the instances. The external operator of a coloured region has
   no effect.

A valid stream usually decodes in the first try, so these steps do
not change its result. Only a valid stream with more octets after its
Huffman data, or with a BMSIZE that is not the MMR length, starts step
3 or 4. The output of the D-Modem encoder never starts these steps
(a check with all the tests). The data of the test `Jbig2.NotValid` can
start them, and they then stop with no error. jbig2dec 0.20 decodes
none of the 8 small streams correctly.

### The encoder and the reference streams

The sample software of Annex K has an encoder too. It codes segments
from a parameter file: the symbols, the symbol IDs and the positions
of the instances. The encoder of D-Modem finds these items in the page
itself. Thus, the two encoders do not make the same segments from the
same page. To compare the coders, `jbig2_recode()` does these steps
for each segment:

1. It decodes the segment, and keeps each coding decision that the
   decoder reads: the integer values, the symbol IDs, the Huffman
   values, the bits that are not in Huffman codes, the generic and
   refinement bitmaps (with their parameters and contexts), and the
   MMR bitmaps.
2. It codes these decisions again with the coders of the encoder: the
   MQ coder, the integer and symbol ID coders, the generic and
   refinement coders (with TPGD, TPGR and the skip mask), the Huffman
   tables, MMR and T.45.
3. It writes the segment header and the parameter fields as they are,
   and then the new coded data.

The coders do not make a choice, with these exceptions. They copy them
from the stream:

- A marker octet after the arithmetic data: only if the data has one.
- An EOFB after MMR data: only if the decoder read one.
- The size of refinement data and of a collective bitmap (RSIZE,
  BMSIZE): the size of the new data.

The 10 conformance streams recode to the same octets (a check with
`Jbig2.ConformanceStreams`, 2026-11). Thus, for the same coding
decisions, the coders of D-Modem make the same octets as the coders
that made the streams. Before this check, the encoder wrote the marker
octet 0xAC after all its arithmetic data. 9 of the 10 streams do not
have it, and only TT1 (the data stream of H.1) has it.

The encoder does not copy the faults of the sample software (refer to
"The sample software"). For example, it codes the export runs that
6.5.10 requires, not two runs of 0.

## The corpus of D-Modem

ITU does not permit the conformance streams in the repository. Thus,
`dsp/test/jbig2_corpus/` has 16 streams of our own that use the same
coding items. The program `dsp/test/jbig2_corpus.cpp` draws all the
images: a font of 8 glyphs (5 by 7 pels, our own design), rows of these
glyphs, a frame and a dithered grey ramp. It codes each segment from a
tape of coding decisions with `replay()`, as `jbig2_recode()` does.
Thus it can code parameters that `jbig2_encode()` does not use, and
the faults of the sample software. The streams E01 to E06 are the
output of `jbig2_encode()` and `jbig2_encode_dict()`.

| Stream | Coding items | Same items as |
|---|---|---|
| G01 | A 1728 by 2339 page, one generic region, MMR | F01_200_TT9 |
| G02 | A 1728 by 1169 page, one generic region, GBTEMPLATE 0, nominal AT pels | F01_200_TT10 |
| G03 | A striped page (4 stripes, end of stripe segments), GBTEMPLATE 0 to 3, AT pels that are not nominal, TPGD | TT4, page 2 of TT1 |
| G04 | EXTTEMPLATE 1 with its 12 nominal AT pels | TT7 |
| T01 | Huffman: two dictionaries (a collective bitmap with MMR, and one that is not coded), a symbol ID table, 4 strips, BOTTOMLEFT; a generic region with MMR | TT2 |
| T02 | Arithmetic: SDTEMPLATE 0 with AT pels that are not nominal; 4 strips, SBDSOFFSET 2; a transposed region (BOTTOMRIGHT, XOR); a generic region | TT3 |
| T03 | SDREFAGG 1 (a refinement, and an aggregation of 3 instances with one refinement); a text region with these symbols | TT5 |
| T04 | Text refinement: arithmetic (SBRTEMPLATE 0, RAT pels, TOPRIGHT, refinements larger than the symbol) and Huffman (SBRTEMPLATE 1, RSIZE); a generic refinement region with TPGR and REPLACE | TT6 |
| E01 | The encoder, T.89 profile 1 (Huffman, MMR), 2 stripes | TT2 |
| E02 | The encoder, `refine` 2: intermediate text regions and generic refinement regions with TPGR | TT6 |
| E03, E04 | The encoder, halftone regions with arithmetic coding and with MMR | page 3 of TT1 |
| E05 | The encoder, a coloured page: a colour palette, coloured text regions with refinement, coloured generic regions | TT8 |
| E06 | The encoder, two pages and a dictionary of no page (page 0) | TT1 |
| S01 | Sample software: a Huffman dictionary with MMR data for each symbol; its symbol ID codes; T = CURT + SBSTRIPS | TT2 |
| S02 | Sample software: export runs 0, 0; its refinement and aggregation syntax, IAID of log2(SDNUMEXSYMS) bits, its refinement template 0; a text region that refers to no dictionary | TT3, TT5 |
| S03 | Sample software: text refinement with no IAIT and T = 0, IAFS for the first instance only, NCOMP 3 colour; a generic region that is not coloured (not drawn) | TT6, TT8 |

`corpus.tsv` gives the same items for each stream. The ctest
`jbig2_corpus` (label quick) makes each stream again and does these
checks:

1. The stream decodes, and its pages are the expected pages. For a
   coloured page, each pel of value 1 has its colour, and the other
   pels are white.
2. `jbig2_recode()` codes the stream again to the same octets.
3. The streams and the pages are the same as the files in the tree.

The expected pages come from the images that the program drew, not
from the decoder. If a segment does not decode, the program gives the
coding decisions that the decoder decoded, and the number of the
segment. To write the files again after a change, run
`build/dsp/test/jbig2_corpus dsp/test/jbig2_corpus`.

jbig2dec 0.20 decodes G01, G02, G03, T01, T02, E01 to E04 and E06 to
the expected pages (a check outside the tests, 2026-11). It does not
decode the other streams correctly, for the causes that "Decoders
outside D-Modem" gives, and because it does not have the faults of the
sample software (S01 to S03).

## Corrections (2026-11)

| Error | Correction |
|---|---|
| D-Modem had no JBIG2 coder. A T.44 page in mode 4, which has JBIG2 masks, gave no image. | `dsp/jbig2.cpp` decodes JBIG2 and encodes the T.89 profiles. T.44 mode 4 uses it. |

The tests `Jbig2.AnnexH` and `T44.Mode4HandWritten` check this
correction.

| Error | Correction |
|---|---|
| The encoder was lossless only. It did not merge symbols that are almost the same, and it did not make refinement or halftone regions. | The options `lossy`, `match`, `refine`, `halftone`, `halftone_areas` and `cell` add these items. |
| T.44 fax pages used only lossless JBIG2 text. | `T44Options::jbig2` and `mrc_jbig2` of `t30_config` (off by default) add symbol matching, refinement and halftone regions to the mode 4 masks |

The tests `Jbig2.LossySymbols`, `Jbig2.Halftone`, `T44.Mode4LossyJbig2`
and `T30Colour.SendsMrcPages` check these corrections.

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

| Error | Correction |
|---|---|
| The encoder wrote the marker octet 0xAC after its arithmetic data. The encoder of the Annex K sample software does not, and 9 of the 10 conformance streams do not have it. | FLUSH ends the data with 0xFF only. Each arithmetic segment is 1 octet shorter. |
| The generic coder of the encoder did not code TPGD or the skip mask. | It codes them. The recoder uses them. |
| There was no method to compare the coders of the encoder with the conformance streams. | `jbig2_recode()` codes the decisions of each segment again. All 10 streams recode to the same octets. |

The tests `Jbig2.RecodeAnnexH`, `Jbig2.RecodeEncoderOutput` and
`Jbig2.ConformanceStreams` check these corrections.

| Error | Correction |
|---|---|
| The decoder did not decode the colour extension (Amendment 3). A colour palette segment had no effect, and a coloured region did not decode (its colour data was read as coded data). | The decoder reads colour palette segments, GBFGCOLID and the colour section. It keeps the colour of each pel and of each symbol instance. |
| The encoder could not make the extended template or coloured pages. | The options `ext_template` and `colour` add these items. |

The tests `Jbig2.ColourRoundTrip`, `Jbig2.ColourPalette`,
`Jbig2.SampleSoftwareColour` and `Jbig2.EncoderExtendedTemplate` check
these corrections.

| Error | Correction |
|---|---|
| Five of the 10 conformance streams of Annex K (TT1, TT2, TT5, TT6, TT8) did not decode, because the sample software that made them does not follow the Recommendation. | If a segment does not decode as the Recommendation tells, the decoder decodes it as the sample decoder does. All 10 streams decode to their reference bitmaps. Refer to "The conformance data of Annex K". |

The test `Jbig2.SampleSoftwareHuffman` and the check of the conformance
data outside the tests check this correction.

| Error | Correction |
|---|---|
| The Huffman code lengths of the encoder (the symbol ID table) came from a heap with no order for nodes of the same weight. Each C++ library gave a different tree. Thus the encoder gave different octets on Linux, macOS and Windows. | Nodes of the same weight are in the order of their numbers. The encoder gives the same octets on each platform. |

The ctest `jbig2_corpus` checks this correction on each platform of the CI.
