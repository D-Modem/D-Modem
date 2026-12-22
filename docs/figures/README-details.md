# Figures: technical details

## The files

| File | Content |
|---|---|
| `dmfig.sty` | The colours, the TikZ styles and the macros of all figures |
| `build.sh` | The script that makes the SVG files |
| `dark.css` | The colours of the SVG files in a dark theme |
| `docs/<folder>/fig/<name>.tex` | One figure: one `tikzpicture` |
| `docs/<folder>/fig/<name>.svg` | The SVG file of that figure. `build.sh` makes it. |

## The styles and the macros

| Item | Use it for |
|---|---|
| `dmfigure` | The style of each `tikzpicture`. It sets the font, the lines and the arrows. |
| `call`, `answer` | A box of the call modem or of the answer modem |
| `neutral`, `accent` | A box of a different item, or of an item to show |
| `note`, `sub` | Grey text: a note, or the second line of a box |
| `axis`, `gap`, `event` | An axis; a period with no signal; an arrow from a signal to the step that it causes |
| `\dmlane{y}{name}{segments}` | One lane of a timeline. Each segment is `length/style/label`. The style `silence` draws a line, not a box. |
| `\dmtimeaxis{y}{x}` | The time axis under the lanes |
| `\dmfields{y}{fields}` | A row of fields of a frame. Each field is `width/style/label/sub`. |
| `\dmbox{x1}{y}{x2}{style}{label}{sub}` | One box, with an optional second line |

Put a label that has a comma in braces, for example `{CM, JM}`.

## Add a figure

1. Write `docs/<folder>/fig/<name>.tex`. Start with the licence lines and
   a comment that gives the clause of the standard. Use only the styles
   and the macros of `dmfig.sty`.
2. Make the SVG file:

   ```sh
   sh docs/figures/build.sh docs/standards/fig/<name>.tex
   ```

   With no arguments, the script makes all figures.

3. Put the figure in the page, with its caption in the next paragraph:

   ```markdown
   ![The text for a screen reader.](fig/<name>.svg)

   *Figure 1 – The caption.*
   ```

   Number the figures from 1 in each page. The manual numbers the
   figures again for each chapter. It uses the caption text after the
   dash. If the figure is not to scale, write "Not to scale" in the
   caption.

4. Commit the `.tex` file and the `.svg` file together.

## Rules

- Do not edit an SVG file by hand. On main, the `Figures` workflow
  makes all SVG files again and commits the changes.
- Get each value from the text of the page, or from the code of D-Modem.
- Write the labels and the captions in the same simple English as the
  pages.
- Use `call` for the call modem and `answer` for the answer modem in all
  figures.

## The build

`build.sh` puts each figure in a `standalone` document with the fonts
of the manual. It runs `latex` with the `dvisvgm` driver of PGF, and
`dvisvgm --no-fonts` changes the text to paths. Thus, the SVG file needs
no fonts. The page colour (white) is the background. Then the script
puts the style of `dark.css` in the SVG file. When the browser or the
operating system uses a dark theme (`prefers-color-scheme: dark`), the
style changes each colour of `dmfig.sty` to a dark colour. If you add
a colour to `dmfig.sty`, add its dark colour to `dark.css`. The
intermediate files go to `build/docs/figures`.

A pull request builds only the figures that it changes. A change to
`dmfig.sty` or to `build.sh` builds all figures.

`docs/manual/build.py` finds each figure and its caption in a page. It
puts a LaTeX `figure` in the place of the image, and inputs the `.tex`
file. A figure wider than the text gets the width of the text.
