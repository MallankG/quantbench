# The look of the website

A chip maker's data book lists each measured value beside the limit it had to meet, and says how it was measured. QuantBench's scores do the same, so the site is drawn like one. [LatencyEngine](https://latencyengine.vercel.app) is the second volume of the series: same type and same rules, another cover colour.

## Rules

1. **One cover colour, and only on the cover.** Mulberry fills the band on top of each page (`.cover` in [styles.css](src/styles.css)). Below it the page is ink on plain paper.
2. **Colour belongs to the data.** Blue buys, red sells, amber is you or the message we follow, green is reached, orange is missed. Buttons, links and chosen things are ink, so nothing competes with a chart.
3. **Colour is never alone.** Every state also has an icon and a word, every chart also has its numbers as a table.
4. **Lines before boxes.** A thick line opens a section, thin lines part the rows. A box holds something you can work with. There is no box in a box, only a pale ground (`well`) for code and empty places.
5. **Misses stay loud.** The row of marks shows all tests, one mark each, and the misses are the brightest of them.

## Type

One family, Archivo, in three widths. Numbers are always tabular, so columns line up.

| Use | Width | How |
|---|---|---|
| Page and section names | 112% | `broad`, `h1`, `h2` |
| Reading, forms | 100% | nothing to do |
| Tables, axes, labels | 86 to 92% | `narrow` |

Code and bytes are in Geist Mono.

## Colours

The names are the ones that shadcn/ui uses, plus our own. All are in [styles.css](src/styles.css), once for light and once for dark.

| Name | Meaning |
|---|---|
| `cover`, `cover-ink`, `cover-soft`, `cover-line`, `cover-miss` | The band. Inside `.cover` the normal names point to these, so any part can stand on it |
| `primary` | Ink: buttons and chosen things |
| `ring` | The outline around the thing that has the keyboard |
| `buy`, `sell`, `signal` | The market, and you |
| `good`, `miss` | Results |
| `s1` to `s4` | Lines in a chart, always in this order. All pairs stay apart for the common kinds of colour blindness, in light and in dark |

A unit test works out the contrast of each text colour on its ground, so a new colour must be a plain hex value.

## Parts

- [Page.tsx](src/parts/Page.tsx): the band with the name of the page, sections, panels, the measure of the page.
- [Marks.tsx](src/parts/Marks.tsx): the row of marks and its key.
- [components/ui](src/components/ui): controls from shadcn/ui, copied here and drawn to these rules.

## Small screens

Everything works at 360 pixels. Tables turn into rows with their own labels, the map of the system stands upright, menus and buttons are at least 40 pixels high. The browser tests check three widths, both colour themes and that no menu text is cut off.
