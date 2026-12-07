# MNP 7

MNP 7 is the second data compression of MNP. Microcom calls it
Enhanced Data Compression. It replaces MNP 5 on a call where both
modems have it. No specification is public.

The statements on this page come from the firmware of a Microcom
QX/12K, rev 1.3 (two Z80 EPROMs, 27-0000166-001 and 27-0000167-001),
unless the statement names a different source. We ran the MNP 7 code
of this firmware in a Z80 emulator. The D-Modem coder gives the same
octets as the firmware.

## Summary

- MNP 7 uses one adaptive binary Huffman tree for each previous
  character. Thus, there are 256 trees (a first-order Markov model).
- The trees start empty. There are no fixed code tables. The two
  modems change their trees with the same rules, thus the trees stay
  the same on the two sides.
- A character that its tree does not have goes as an escape code and
  then 8 literal bits.
- After 3 identical characters, a 4-bit run count follows.
- Parameter 9 of the LR offers MNP 7 with the 0x02 bit.

## On the line

### Negotiation

Parameter 9 of the LR has one octet:

| Bit | Meaning |
|---|---|
| 0x01 | MNP 5 |
| 0x02 | MNP 7 |

The QX/12K does an AND of its setting and the received octet. If the
result has the two bits, the modem uses MNP 7. The COMPRESSION setting
of the QX/12K (`COMP n`) has the values 0 (off), 1 (MNP 5), 2 (MNP 7)
and 3 (both). The factory value is 3.

The QX/12K also sends parameter 0x0C (1 octet). It does not use the
MNP 10 meaning of this parameter. Its 0x10 and 0x20 bits select a
faster line speed after the link starts (probably 3200 and 4000
bit/s). The 0x01 and 0x08 bits are not known. Refer to the analysis in
the project files (`firmware/microcom/qx12k-1.3/analysis/`).

### The bit stream

- The first bit of a code goes into bit 0 of the octet (LSB first).
- The stream continues from one LT frame to the next. Only a flush
  puts the stream on an octet boundary.

## The model

### Memory

- 256 root pointers, one for each previous character.
- A pool of 1000 nodes. Each node has two entries. An entry is a leaf
  (a character), a pointer to a child node, or empty. Each entry has a
  16-bit weight.
- Each tree is also a list of its nodes, from the root. The list keeps
  the entries in order of weight, from high to low (the sibling
  property of adaptive Huffman coding). The last node of the list holds
  the escape.

### Codes

| Item | Bits |
|---|---|
| A character in entry k of node X | The path from the root to X (0 = entry 0, 1 = entry 1), then k. For entry 1 of the last node, a 0 follows. |
| Escape, entry 1 of the last node is empty | 1 |
| Escape, entry 1 of the last node is a leaf | The path to the last node, then 1, then 1 |
| Literal | 8 bits, LSB first. A 0 follows the literal 0xFF. |
| Run count | 4 bits, LSB first |

A character with no tree for its previous character goes as a literal
with no escape. Then the modem makes the tree: a root with the
character (weight 1) and an empty entry.

### Adding a character

After an escape and a literal, the modem adds the character to the
last node L. If entry 1 of L is not a leaf, the character goes there
with weight 1. Else, a new node goes after L. The new node gets the old
leaf and the new character, and the modem does the update on the new
character.

### Update

The modem adds 1 to the weight of the entry. Then it moves the entry
up the list past each entry with a smaller weight. Then it does the
same for the entry in the parent node, up to the root. At the root, if
an entry has the weight 0x2000 or more, the modem does a rescale of
all trees. Else, it puts the larger entry of the start node first.

### Run-length coding

Characters 1 to 3 of a run go as usual. The modem counts the next
characters and does not send them. At the next different character (or
at a flush), it sends the count (0 to 14). At 15, it sends 15 at once
and continues to count. The run characters do not change the trees.

### Flush

The sender flushes when the DTE gives no more data. A flush has:

1. The run count, if a run is open.
2. The escape of the current tree (if the tree is there).
3. 1 bits to the end of the octet, and one more octet of 1 bits.

The receiver sees a literal 0xFF and then a 1 bit (a data 0xFF has a 0
bit). This is the sync mark. The receiver discards the rest of the
octet.

### Rescale

The modem does the rescale on all trees, from previous character 255
down to 0. For each tree, it divides each leaf weight by 2, removes the
leaves with weight 0 and the nodes that they make unnecessary, and
sorts the entries again.

### Memory full

The sender examines the free nodes before each character. If no node is
free, it flushes. Then it does the rescale of all trees. Then it
removes complete trees, in turn, until a node is free. The receiver
does the same procedure when it gets a sync mark and has no free node.

## Compression

These are results of the firmware code:

| Data | Ratio (out / in) |
|---|---|
| English text and source code, 2.4 KB | 0.62 |
| The same text, 40 times | 0.40 |
| Random octets | 1.24 |

The coder does not stop on data that it cannot compress. Microcom
claimed up to 3:1 on text (secondary source: Wikipedia).

## Modems that have MNP 7

| Modem | Source |
|---|---|
| Microcom QX/12K | Firmware rev 1.3 (this page) |
| Microcom QX/2400t | One secondary source (Datapro) |
| Multi-Tech MT224EM7 (MNP 5 and MNP 7) | One secondary source |

The V.32 modems with MNP 9 also have MNP 7 (refer to [MNP 9](mnp9.md)).

## Patents

We found no patent that describes the MNP 7 compression. Two Microcom
patents describe the MNP 5 coder: US 4,748,638 and US 5,027,376. They
describe an adaptive code of order 0, not a Markov model. Both patents
are expired.

## D-Modem

`link/mnp7.cpp` (class `Mnp7`) has the MNP 7 encoder and decoder. It
keeps the node addresses and the free list of the firmware, thus the
output is the same as the firmware output in all conditions.

- When MNP 5 is on (`%C1` or `%C3`), the LR offers MNP 5 and MNP 7
  (parameter 9 = 0x03).
- As the responder, D-Modem uses MNP 7 if the initiator offers it,
  else MNP 5. The response LR has parameter 9 = 0x02 for MNP 7.
- V.42bis in MNP has priority over MNP 7 and MNP 5.
- The CONNECT message and ATI11 show the compression as `MNP7`.

The test `Link.Mnp7` (`link/test/link_test.cpp`) has test vectors from
the firmware. It also compares long inputs with the firmware output:
one input fills the node pool, and one makes the rescale occur.

## MNP 8

No modem with MNP 8 is known. Wikipedia says that "there was apparently
no MNP 8 released" (secondary source). Other secondary sources say
that MNP 8 was to add MNP 7 to half duplex links. We found no
specification, no product and no firmware for it.
