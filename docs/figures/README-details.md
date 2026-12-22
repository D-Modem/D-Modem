# Figures: technical details

## The files

| File | Content |
|---|---|
| `diagrams.py` | The classes that draw each type of figure, and the style of all figures |
| `standards.py` | The figures of the pages in `docs/standards` |
| `make.py` | The script that writes the SVG files |

The SVG files of `standards.py` go to `docs/standards/fig`.

## The types of figure

| Class | Use it for |
|---|---|
| `Timeline` | The signals of two or more modems, against time |
| `FieldRow` | The fields of a frame, or of a bit sequence |
| `Spectrum` | Tones and frequency bands |
| `Constellation` | The points of a QAM or PSK signal |
| `BlockDiagram` | Boxes and the connections between them |

Each class is a subclass of `Figure`. `Figure` has the canvas, the
colours, the fonts and the drawing primitives (`rect`, `line`, `text`,
`label_box` and others). To add an item that a class does not draw,
call a primitive on the figure that the class returns.

## Add a figure

1. Add a function to `standards.py` (or to a new module for a different
   folder). The function returns the figure. Its docstring gives the
   clause of the standard.
2. Add the file name and the function to `FIGURES`.
3. Run the script:

   ```sh
   python3 docs/figures/make.py
   ```

4. Put the figure in the page, with its caption in the next paragraph:

   ```markdown
   ![The text for a screen reader.](fig/v8-exchange.svg)

   *Figure 1 – The caption.*
   ```

   Number the figures from 1 in each page. The manual numbers the
   figures again for each chapter. It uses the caption text after the
   dash.

5. Commit the script and the SVG file together.

## Rules

- Do not edit an SVG file by hand. The CI workflow `Figures` runs
  `make.py --check`. The check fails if an SVG file is not the output of
  the script.
- Get each value from the text of the page, or from the code of D-Modem.
  If the figure is not to scale, write "Not to scale" in its notes.
- Write the labels and the captions in the same simple English as the
  pages.
- Use the fills of `FILLS`: `call` for the call modem, `answer` for the
  answer modem, and `neutral` or `accent` for other items.

## The manual

`docs/manual/build.py` finds each figure and its caption in a page. It
converts the SVG file to PDF with `rsvg-convert` (Debian package
`librsvg2-bin`) and puts a LaTeX figure in the place of the image. A
figure 680 px wide gets the full width of the text. A narrower figure
gets the same scale.
