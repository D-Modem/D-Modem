# JBIG2 test corpus

These 16 JBIG2 streams use the same coding items as the 10 conformance
streams of T.88 Annex K. The program `dsp/test/jbig2_corpus.cpp` draws
all the images, so the corpus has no ITU data. Each stream has the
pages that it must decode to (`.pbm`, or `.ppm` for a coloured page).
`corpus.tsv` gives the items of each stream.

The ctest `jbig2_corpus` makes the corpus again. It decodes each
stream, codes it again with `jbig2_recode()` and compares the result
with these files. To write the files again, run
`build/dsp/test/jbig2_corpus dsp/test/jbig2_corpus`.

For the full description, refer to "The corpus of D-Modem" in
[T.88: technical details](../../../docs/standards/t88-details.md).
