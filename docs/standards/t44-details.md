# T.44: technical details

This page gives the technical details of T.44. For the summary, refer
to [T.44](t44.md).

## The page – §9.6

| Part | Octets |
|---|---|
| SOP | 0xFF 0xD8 (SOI), APP13 (0xFF 0xED), the length, "MRC" 0, the version (2), the mode (1), the mask coders, the image coders, the mask resolution (2 octets), the page width (4 octets) |
| TN | 0xFF 0xD9 |
| Optional segments | APP13, the length, "MRC" n (n is 9 to 11, or 14 to 254): the gamut of the base colours (OMSgl, OMSgy) and their illuminant (OMSi). A decoder can skip them. Refer to "Other gamuts (§9.2.2)". |
| Each stripe | The SOSt, then the coded mask, the background and the foreground |
| EOP | 0xFF 0xD9 0xFF 0xD9 |

## The segment length – §9.2

The 2-octet length counts the octets after APP13. If two octets are
not sufficient, the 2-octet length is 0, and a 4-octet optional length
follows the 4-octet identifier. The lengths 1 to 5 are reserved.

## The coders (Tables 1 and 2)

| Mask coder bit | Coding | Image coder bit | Coding |
|---|---|---|---|
| 0 | MH | 0 | JPEG, LAB |
| 1 | MR | 1 | JBIG (T.43), LAB |
| 2 | MMR | 2 | T.45, LAB (not in mode 1) |
| 3 | JBIG (T.85) | 3 to 5 | The same codings, YCC |
| 4 | JBIG2 (Annex B) | 7 | Extend |

In mode 1, the mask has one coder. If the page has no coded mask, the
mask coder is 0. If the page has no coded image layer, the image coder
is 0.

### YCC image layers (Table 2 bits 3 to 5)

An image layer with a coder of bits 3 to 5 has its samples in ITU-YCC
(T.42 6.2.2), not in CIELAB. T.30 DIS bit 119 tells that a fax machine
accepts these layers.

- Y is the luma, 0 to 255. Cb and Cr are the colour differences. The
  value 128 is 0.
- The conversion from sR'G'B' uses the matrix of T.42 Appendix III,
  full range. There is no gamut and no illuminant.
- A grey layer has only Y. The grey level is Y.
- In modes 2 to 4, the base colour in the SLC of a YCC layer is also in
  YCC. White is 0xFF 0x80 0x80. Black is 0x00 0x80 0x80.
- In mode 1, the SOSt has no coder for each layer. D-Modem reads the
  SOSt colours as YCC when the SOP gives only YCC image coders.
- A T.45 layer with bit 5 has the colour interpreter 2 (YCC, 8 bits)
  if it has no CLIe.
- A T.43 layer with bit 4 has YCC in the place of L*, a* and b*. This
  applies to the colour type, to the grey type (Y) and to the palette
  entries.

Bit 7 of each coder octet tells that one more octet follows. The bits
of the next octet continue the numbers: bit 0 of the second octet is
coder 8. The type of stripe (Table 3) uses the same method for layers
8 and up.

## Other gamuts – §9.2.2

The default CIELAB of T.42 has the illuminant D50 and the gamut L* 0 to
100, a* -85 to 85, b* -75 to 125. A page can use a different gamut and a
different illuminant:

- A JPEG image layer gives its gamut in G3FAX1 and its illuminant in
  G3FAX2 (T.4 E.6.6 and E.6.7). These APP1 segments are in the JPEG data.
- The base colours (the SOSt colours of mode 1 and the SLC base colours
  of the image layers) use the gamut and the illuminant of the optional
  segments after the TN:

| Segment | Octets |
|---|---|
| OMSgl (§9.2.2.1) | APP13, the length (18), "MRC" 10, then for L*, a* and b* the offset of the zero point (2) and the span of the range (2). The values are signed. |
| OMSi (§9.2.2.2) | APP13, the length (10), "MRC" 11, the illuminant code of T.4 E.6.7 (4) |
| OMSgy (§9.2.2.3) | APP13, the length (18), "MRC" 9, then for Y, Cb and Cr the offset (2) and the span in thousandths (2) |

- The OMSgl value of a sample is L = (255 / Q) × L* + P. P is the offset
  and Q is the span. The default is 0, 100, 128, 170, 96, 200.
- The OMSgy value of a sample is NY = (255 / (Q / 1000)) × Y + P. The
  default is 0, 1000, 128, 1000, 128, 1000.
- T.44 gives the OMSi for further study, except for D50. For YCC, the
  illuminant is always D65.

## The SOSt – §9.3

| Field | Octets |
|---|---|
| APP13, the length, "MRC" 1 | 8 |
| The type of stripe: bit 0 background, bit 1 mask, bit 2 foreground | 1 |
| The background colour (default white: 0xFF 0x80 0x60) | 3 |
| The foreground colour (default black: 0x00 0x80 0x60) | 3 |
| The offsets of the background and of the foreground (x, y) | 16 |
| The stripe height | 4 |
| The coded length of the mask (0 if no mask) | 4 |

A stripe with two or more layers must have the mask. A stripe with
only a foreground has a mask of all 1. The resolution of an image
layer is an integral factor of the mask resolution.

## Modes 2 and 3 (Annex A)

The SOP is the same as in mode 1, but the version is 0 (A.9.2.1) and
the mode is 2 or 3. The SOSt has only the type of stripe (Table 3).
Then each layer has these marker segments, and its coded data:

| Part | Octets |
|---|---|
| SLC | APP13, the length (30), "MRC" 2, the layer number (1), the coder (2 or more), the resolution (2), the width and the height (4 each, in mask pels), the layer base colour (3), the offset (x, y: 4 each) |
| Encoder segments (EMSe) | APP13, the length, "MRC" 12 to 254, the parameters. Foreign segments (APPn) can also be here. |
| EOH | APP13, the length (10), "MRC" 255, the length of the coded data (4) |
| The coded data | That many octets |

The first octet of the coder tells if the layer has coded data (bit 0)
and if the coder is from Table 2 (bit 1, an image layer) or Table 1
(a mask layer). The second octet is the bit number of the coder in
that table. A layer with no coded data has an EOH with a length of 0.

The layers come in this sequence: the main mask (layer 2), the
background (1), the foreground (3), then layers 4, 5, 6 and more. The
first SLC after the SOSt is always that of a mask, with or without
coded data. Its height is the height of the stripe.

### The layers of a stripe (A.6.4, A.7.4)

- Layer 1 is the background. Layers 2, 4, 6 and more are masks. Layers
  3, 5, 7 and more are images.
- Mode 2 has layers 1 to 3 only. Mode 3 can have more.
- The main mask is the full width and height of the stripe. A
  different layer can be smaller, at an offset in the stripe.
- The decoder draws the background first. Then it draws each image in
  the sequence of the numbers. An image shows where the mask below it
  (layer 3 above layer 2, 5 above 4) is 1. An image, or a part of it,
  that has no mask is drawn over its area.
- A layer with no coded data is its base colour. The default base
  colour of the background is white. The default base colour of the
  other image layers is black.

## Mode 4 (Annex B)

Mode 4 is mode 2 or 3 with more marker segments. The SOP gives mode 4.

| Segment | Octets |
|---|---|
| SDMc (B.6.4.1) | APP13, the length (0 and a 4-octet optional length if necessary), "MRC" 3, the ID (4), the scope (1: 0 document, 1 page, 2 stripe, 3 layer), the shared data |
| SDMd (B.6.4.2) | APP13, the length, "MRC" 4, the disposition (bit 0 use, bit 1 forget), the count (2), the IDs (4 each) |
| JB2e (B.6.3) | APP13, the length, "MRC" 12, the T88Options: bits 0 to 2 the T.89 profiles 1 to 3, bit 6 colour tags follow, bit 7 extend |
| CLIe (B.6.5.1) | APP13, the length, "MRC" 13, the colour interpreter (1) |
| G3FAX6 (B.6.5.4.1) | APP3 (0xFF 0xE3), a 4-octet length, "G3FAX" 6 (or "G4FAX" 6), the table ID (2), the number of entries (4), the entries (3 components each) |

- An SDMc can be between stripes. An SDMd, a JB2e, a CLIe and a G3FAX6
  palette come between the SLC and the EOH of a layer.
- "Use" tells that the next layer uses the shared data. "Forget"
  deletes it: at once, or after the layer if "use" is also set.
- A JBIG2 mask is a sequence of JBIG2 segments (T.88 D.3, embedded)
  for one JBIG2 page. The shared data that the layer uses comes before
  them. Thus, a symbol dictionary can be shared by the stripes.
- A T.45 image layer (Table 2 bit 2, or bit 5 for YCC) is a list of
  colour values. The CLIe tells their meaning:

| Interpreter | Values |
|---|---|
| 0, 1 | CIELAB, 8 or 12 bits a component (the default for bit 2) |
| 2, 3 | YCC, 8 or 12 bits a component (the default for bit 5) |
| 16, 17, 18 | One bit for each primary: RGB, CMY, CMYK |
| 32, 33 | An index into the G3FAX6 palette: CIELAB or YCC entries |

### The scope of shared data (B.4, Table B.2)

The scope octet of the SDMc tells when the decoder can forget the
shared data. A forget in an SDMd also forgets it.

| Scope | The decoder forgets the data |
|---|---|
| 0, global | At the end of the document |
| 1, page | At the next EOP |
| 2, stripe | At the next SOSt |
| 3, layer | At the next SLC |

The IDs are unique in the document.

### Colour tags (B.5.2)

When the mask below a T.45 layer is JBIG2 with only text regions, and
the T.45 layer has one value for each symbol instance, the values are
colour tags. The decoder draws each symbol of the mask in its colour,
in the sequence that the JBIG2 decoder finds the symbols. The
resolution, size and offset of the foreground are then those of the
mask. In other cases, the values are a raster of the layer, a row after
a different row.

## T.44 in D-Modem

| Item | D-Modem |
|---|---|
| Encoder (`dsp/t44.cpp`) | Modes 1 to 4 (`T44Options::mode`). The mask in T.85 (JBIG) or MH. The image layers in JPEG, in CIELAB or, with `T44Options::ycc`, in YCC (Table 2 bit 3). With `T44Options::gamut` and `T44Options::illuminant` (CIELAB only), the JPEG layers have G3FAX1 and G3FAX2, the base colours use the same gamut and illuminant, and the page has an OMSgl and an OMSi after the TN. The encoder writes only the segments that are not the default. The colour tags stay in the default CIELAB. With YCC, the base colours and the colour tags are also in YCC (bit 5, CLIe interpreter 2). In mode 1, a page with no coded image layer is always in CIELAB, because its SOP image coder is 0 and cannot tell YCC. Stripes of 256 lines. A stripe with no text has only the background, at full resolution. A layer of one colour is not coded. In mode 3, text of 2 to 6 flat colours in a stripe has a mask and a base colour for each colour (layers 2 and 3, 4 and 5, and more), and no foreground JPEG. Each mask after the main mask has the size of its text, at an offset. In mode 4, the masks are JBIG2 (T.89 profiles 1 and 2). The symbols that are in two or more stripes go in one SDMc (scope page, ID `T44Options::shared_id`). Each mask uses it with an SDMd, and an SDMd forgets it before the EOP. When each symbol of a stripe is one flat colour, the foreground is a T.45 colour tag for each symbol (CIELAB, 8 bits). Otherwise it is a JPEG. With `T44Options::jbig2`, the masks also use the lossy and other coding of the JBIG2 encoder: `T44_JBIG2_MATCH` (symbol matching, lossy; `T44Options::jbig2_match` is the limit of a match), `T44_JBIG2_REFINE` (symbol matching and refinement of each symbol instance, lossless) and `T44_JBIG2_HALFTONE` (halftone regions for the dithered areas of a stripe). Refer to "Lossy JBIG2 masks" below. MRCbw (`T44Options::bw`, T.4 H.5.5): each stripe has only the mask (layer 2). A pel that is darker than the middle grey is black. The SOP has no image coders. |
| Decoder | Modes 1 to 4. Masks in MH, MR, MMR, JBIG or JBIG2, at all resolutions that divide that of the main mask. Image layers in JPEG, T.43 or T.45. Offsets, lower layer resolutions and the 4-octet length. Up to 28 layers in a stripe. Mode 4: shared data (a maximum of 16 Mbyte), use and forget, the scope of the SDMc, the JB2e, colour tags, all the colour interpreters of the CLIe and the G3FAX6 palette. JPEG layers with 8 or 12 bits. Image layers in CIELAB or YCC (Table 2 bits 0 to 5), with the conversions of `dsp/jpeg.cpp`. The gamut and the illuminant of each JPEG layer (G3FAX1, G3FAX2), and of the base colours (OMSgl, OMSi, OMSgy). An OMSgl with a span of 0 or less, or an OMSi with an illuminant that `t42_white()` does not know, has no effect. Other optional segments, encoder segments and foreign segments are skipped. With a `T44Shared` (the `doc` of `t44_decode()`), the global shared data stays for the next pages of the document. MRCbw (`bw` of `t44_decode()`): the decoder does not use the image layers. The pels of the masks are black, and the other pels are white. |
| T.30 (`dsp/t30.cpp`) | The DIS offers mode 4, T.45 (bit 116), SharedDataMemory level 1, T.89 profiles 2 and 3, and YCC image layers (bit 119). The sender uses mode 4 if the far end offers these, else mode 3, 2 or 1 as the far end offers. The mask of modes 1 to 3 is in T.85 when the far end has bit 78, else in MH. The sender uses YCC when `mrc_ycc` is set and the far end has bit 119. The DIS offers MRCbw (bit 115). With `mrcbw`, the sender sends black and white pages as MRCbw. With `mrc_jbig2`, the sender uses lossy and other JBIG2 coding for the mode 4 masks. The receiver keeps the global shared data from one page to the next, and forgets it at EOP or EOM. |
| Not implemented | The encoder does not write an OMSgy, and it does not write shared data of the scope global. The T.43 layers use the default gamut and illuminant (`dsp/t43.cpp` does not read G3FAX1 and G3FAX2). |

### Lossy JBIG2 masks

`T44Options::jbig2` (and `mrc_jbig2` of `t30_config`) sets the JBIG2
coding of the mode 4 masks. The default (0) is lossless symbol coding.

| Bit | Coding | The page |
|---|---|---|
| `T44_JBIG2_MATCH` (1) | Symbols that are almost the same are one symbol | Lossy. Nearly all the pels of the mask stay. |
| `T44_JBIG2_REFINE` (2) | Symbol matching, then each symbol instance is refined to its exact bitmap (`refine` 1 of the JBIG2 encoder) | Lossless |
| `T44_JBIG2_HALFTONE` (4) | The dithered areas of each stripe are halftone regions | The black pels of each cell stay |

- The colour tags (B.5.2) use only the pels of a symbol instance that
  are also in the mask. Thus, colour tags stay possible with symbol
  matching.
- A stripe with a halftone region has no colour tags, because B.5
  permits colour tags only with text regions. Its foreground is a JPEG.
- The JB2e gives T.89 profiles 1 and 2 (0x03). With a halftone region
  or with refinement, it gives profile 2 only (0x02).
- Refinement is not in T.89 profiles 1 to 3, and T.30 does not have a
  DIS value for profiles 4 and 5. Use `T44_JBIG2_REFINE` only for a
  receiver that decodes all of T.88, for example D-Modem.

The tests `T44.*` (`dsp/test/t44_test.cpp`) check these items:

- The SOP octets, and the round trip with each mask coding.
- The stripe types.
- A page as another coder can write it: offsets, MMR, T.43, a
  foreground only.
- Damaged data.
- Mode 2: the SOP, the sequence of the SLCs, the same pels as mode 1,
  and a stripe with a main mask that has no coded data
  (`T44.Mode2`).
- Mode 3: text in two colours comes back exactly, in a seventh of the
  octets of mode 1 (`T44.Mode3TextColours`).
- An N-layer page as another coder can write it: masks at a lower
  resolution and at an offset, layers with no coded data, an image with
  no mask, encoder and foreign segments, the 4-octet length in the SLC
  (`T44.Mode3HandWritten`).
- Damaged data in mode 3 (`T44.Mode3Damaged`).
- Mode 4: text in two colours comes back exactly, with a shared
  dictionary, colour tags and fewer octets than mode 3. Grey text, and
  a page of one stripe (`T44.Mode4ColourTags`).
- Mode 4 over a picture, and text that is not of one colour (a JPEG
  foreground) (`T44.Mode4Foregrounds`).
- A mode 4 page as another coder can write it: each colour interpreter,
  a G3FAX6 palette, and shared data that is used, forgotten or not
  there (`T44.Mode4HandWritten`).
- Damaged data in mode 4 (`T44.Mode4Damaged`).
- YCC image layers in each mode, in colour and in grey: the SOP and
  SLC coders, and the same quality as CIELAB. Text of flat colours in
  modes 3 and 4 comes back exactly. Mode 1 with no coded image layer
  is in CIELAB (`T44.Ycc`).
- YCC layers as another coder can write them: a YCC JPEG, a YCC base
  colour, a T.43 layer in YCC, and mode 1 SOSt colours in YCC
  (`T44.YccHandWritten`).
- A 12-bit JPEG image layer (`T44.Jpeg12Layer`).
- Other gamuts and illuminants from the encoder in each mode, in colour
  and in grey: the OMSgl and the OMSi, G3FAX1 and G3FAX2 in the JPEG
  layers, the same quality as the default CIELAB (less than 2.5 dB
  lower), and text of flat colours that comes back exact. Without the
  OMS segments, the base colours are incorrect (`T44.OtherGamuts`).
- Other gamuts as another coder can write them: a JPEG layer with a
  gamut and the illuminant F11, a base colour in the gamut of the OMSgl
  with the illuminant D75, mode 1 SOSt colours, an OMSgy for YCC, and
  OMS segments that have values that are not valid
  (`T44.OtherGamutsHandWritten`).
- The scope of shared data: global, page, stripe, layer and a scope
  that is not in Table B.2. Global data stays for the next page with a
  `T44Shared`, and page data does not (`T44.SharedDataScope`).
- Lossy JBIG2 masks: symbol matching on glyphs with noise (a smaller
  page, less than 2 % of the text pels changed, with colour tags),
  refinement (an exact page, with colour tags, profile 2), and halftone
  regions on an MRCbw page of a dithered picture (a smaller page, the
  black pels of each cell kept) (`T44.Mode4LossyJbig2`).

## Corrections (2026-11)

| Error | Correction |
|---|---|
| The decoder read the 4-octet optional length before the identifier. 9.2 puts it after the identifier. | The decoder reads it after the identifier, and refuses the reserved lengths 1 to 5 |
| The SOP gave the mask coder and the image coder when no stripe used them (§9.2.1: 0 when there is no coded layer) | The SOP gives 0 for a layer that no stripe codes |

| The decoder did not accept modes 2 and 3 (Annex A): a page in these modes gave no image | The decoder accepts the SLC and EOH of each layer, and N-layer stripes. The encoder can write modes 2 and 3. |
| The decoder did not accept mode 4 (Annex B): a page with JBIG2 masks or T.45 layers gave no image | The decoder accepts shared data, JBIG2 masks, T.45 layers and colour tags. The encoder can write mode 4. |
| The decoder read JPEG and T.43 layers in YCC (Table 2 bits 3 and 4) as CIELAB, and the base colours of YCC layers as CIELAB. The colours were incorrect. | The decoder reads these layers and their base colours as YCC |
| A 12-bit JPEG image layer gave no pels: the decoder used only the 8-bit samples | The decoder converts 12-bit samples with their gamut and illuminant |
| The decoder read an 8-bit JPEG layer with a G3FAX1 or G3FAX2 segment as the default CIELAB. The colours were incorrect. | The decoder converts the samples from their gamut and illuminant to the default CIELAB. It does not convert through sRGB, thus colours outside sRGB stay. |
| The decoder ignored the OMSgl, OMSi and OMSgy segments. Base colours in a different gamut were incorrect. | The decoder reads these segments and converts the base colours |
| The decoder kept shared data until a forget, for all scopes | The decoder forgets the data at the end of its scope (Table B.2) |

The tests `T44.OptionalLength`, `T44.SopCodersOfLayersNotCoded`,
`T44.Mode2`, `T44.Mode3HandWritten`, `T44.Mode4HandWritten`,
`T44.YccHandWritten`, `T44.Jpeg12Layer`, `T44.OtherGamutsHandWritten`
and `T44.SharedDataScope` (`dsp/test/t44_test.cpp`) check these
corrections.
