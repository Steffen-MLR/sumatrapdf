# Multiline Form-Field: Editor-Scrollbalken & passgenauer Druck — Implementierungsplan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Mehrzeilige AcroForm-Textfelder bekommen einen sichtbaren Scrollbalken im Inline-Editor und schrumpfen ihre Schrift automatisch (nur kleiner, Obergrenze = `/DA`-Größe), damit aller Text auf Bildschirm und im Druck sichtbar ist — auch bei nie editierten Feldern.

**Architecture:** Drei Eingriffe. (1) `WS_VSCROLL` im Win32-Inline-Editor (`Canvas.cpp`). (2) Eine Fit-to-Height-Berechnung im multiline-Zweig der mupdf-Appearance-Erzeugung (`write_variable_text` + Spiegelung in `layout_variable_text`), die über den gemeinsamen Appearance-Stream automatisch Bildschirm **und** Druck abdeckt. (3) Ein In-Memory-Flag, das beim Laden eine lokale (nicht persistierte) Appearance-Resynthese mehrzeiliger Textfelder erzwingt, ohne das Dokument als geändert zu markieren.

**Tech Stack:** C++ (SumatraPDF `src/`), C (vendored mupdf `mupdf/source/pdf/`), Win32 EDIT-Control, MSBuild/VS2022. Test-Fixtures: Python 3.7 + reportlab (`<4`).

## Global Constraints

- **Sprache:** Deutsche Umlaute (ä/ö/ü/ß) in allen benutzersichtbaren Texten; keine Ersatzschreibweisen. (Dieser Plan fügt keine neuen UI-Strings hinzu.)
- **mupdf-Eingriffe direkt im vendorten Source** (`mupdf/source`, `mupdf/include`) — etablierter Fork-Weg; `ext/_patches` betrifft andere Libs. Beim nächsten Upstream-Merge nachziehen.
- **Kein Save-Prompt durch Force-Load:** Die Lade-Regeneration darf `MarkNotificationAsModified` **nicht** aufrufen und nur `needs_new_local_ap` (lokaler xref) nutzen.
- **Nur verkleinern:** Schrift nie über `/DA`-Größe (bzw. Auto-Default `12`) hinaus; Untergrenze `FIT_MIN_SIZE = 4.0f`.
- **Scope:** Nur mehrzeilige Textfelder. Einzeilige/Comb-Felder, Checkboxen, Radios, Combos bleiben unverändert.
- **Branch:** `feature/formfill` (kein Worktree — der native MSBuild-Build nutzt den bestehenden inkrementellen Stand in `out/`).
- **Build (aus `upstream-tmp\`, PowerShell):**
  ```
  & "C:\Program Files\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\MSBuild.exe" vs2022\SumatraPDF.sln /t:SumatraPDF /p:Configuration=Debug /p:Platform=x64 /m
  ```
  Erwartung: `Build succeeded` / `0 Error(s)`. Ergebnis: `out\dbg64\SumatraPDF.exe`.
- **Verifikation:** Diese Fork hat **keinen** In-Process-Unit-Harness für mupdf-Appearance- oder Win32-UI-Code (`SumatraUnitTests.cpp` testet nur utils/Flags). Der etablierte Test-Zyklus ist **Build + manuelle GUI-Verifikation** (siehe `spike/STATUS.md`), ergänzt um einen objektiven Appearance-Stream-Check (`spike/inspect_ap.py`) für den Edit-Pfad.

---

## Task 0: Test-Fixtures (Overflow-Formular + AP-Inspektor)

**Files:**
- Create: `spike/make_overflow_form.py`
- Create: `spike/inspect_ap.py`
- Create (generiert): `spike/overflow-form.pdf`

**Interfaces:**
- Produces: `spike/overflow-form.pdf` mit einem mehrzeiligen Textfeld `notes` (Breite 320, Höhe 90, `fontSize=12`, `fieldFlags='multiline'`) und einem überlangen Vorgabewert → erzwingt Überlauf bei 12 pt.
- Produces: `inspect_ap.py <pdf>` — dekomprimiert alle FlateDecode-Streams und listet alle `<size> Tf`-Schriftgrößen (Heuristik zum objektiven Nachweis einer Verkleinerung).

- [ ] **Step 1: Overflow-Formular-Generator schreiben**

`spike/make_overflow_form.py`:

```python
"""Generate a multiline AcroForm PDF whose text field overflows at its
declared font size (12pt). Used to verify the auto-shrink + scrollbar work.
Mirrors the /AP/D -> /AP/N rewrite from make_test_form.py so MuPDF renders
from /AP/N."""
import os
import re
import tempfile

from reportlab.pdfgen import canvas
from reportlab.lib.pagesizes import A4
from reportlab.lib.colors import black, white

OUT = r"D:\Dokumente\code\sumatra-pdf-editor\spike\overflow-form.pdf"

LONG = ("Lorem ipsum dolor sit amet, consectetur adipiscing elit, sed do "
        "eiusmod tempor incididunt ut labore et dolore magna aliqua. Ut enim "
        "ad minim veniam, quis nostrud exercitation ullamco laboris nisi ut "
        "aliquip ex ea commodo consequat. Duis aute irure dolor in "
        "reprehenderit in voluptate velit esse cillum dolore eu fugiat.")


def write_form(path: str) -> None:
    c = canvas.Canvas(path, pagesize=A4)
    c.setFont("Helvetica", 12)
    c.drawString(72, 800, "Multiline overflow test")
    c.drawString(72, 560, "Notes:")
    form = c.acroForm
    form.textfield(
        name="notes", tooltip="Notes (multiline)",
        x=140, y=470, width=320, height=90,
        borderColor=black, fillColor=white, textColor=black,
        fontSize=12, fieldFlags="multiline",
        value=LONG,
    )
    c.save()


_AP_D_RE = re.compile(rb"(/AP\s*<<\s*)/D")


def rewrite_ap_dn(src: str, dst: str) -> int:
    with open(src, "rb") as f:
        data = f.read()
    new_data, count = _AP_D_RE.subn(rb"\1/N", data)
    with open(dst, "wb") as f:
        f.write(new_data)
    return count


def build():
    with tempfile.NamedTemporaryFile(suffix=".pdf", delete=False) as tmp:
        tmp_path = tmp.name
    try:
        write_form(tmp_path)
        n = rewrite_ap_dn(tmp_path, OUT)
        print(f"rewrote {n} /AP/D -> /AP/N entries")
    finally:
        if os.path.exists(tmp_path):
            os.unlink(tmp_path)
    print(f"wrote {OUT}")


if __name__ == "__main__":
    build()
```

- [ ] **Step 2: AP-Inspektor schreiben**

`spike/inspect_ap.py`:

```python
"""Decode all FlateDecode streams in a PDF and report every '<size> Tf'
font-size token found. Heuristic objective check that an appearance was
regenerated with a reduced font size."""
import re
import sys
import zlib

TF_RE = re.compile(rb"/[A-Za-z0-9+.\-]+\s+([0-9]+(?:\.[0-9]+)?)\s+Tf")


def main(path: str) -> None:
    data = open(path, "rb").read()
    sizes = []
    for m in re.finditer(rb"stream\r?\n(.*?)endstream", data, re.S):
        raw = m.group(1).rstrip(b"\r\n")
        try:
            dec = zlib.decompress(raw)
        except Exception:
            continue
        for tf in TF_RE.finditer(dec):
            sizes.append(float(tf.group(1)))
    # also scan uncompressed content
    for tf in TF_RE.finditer(data):
        sizes.append(float(tf.group(1)))
    print("Tf font sizes found:", sorted(set(sizes)))


if __name__ == "__main__":
    main(sys.argv[1])
```

- [ ] **Step 3: Fixture erzeugen**

Run (aus Repo-Root, nicht `upstream-tmp`):
```
python D:\Dokumente\code\sumatra-pdf-editor\spike\make_overflow_form.py
```
Expected: `wrote D:\...\spike\overflow-form.pdf` und `rewrote 1 /AP/D -> /AP/N entries` (oder `0`, falls reportlab bereits /N nutzt — beides ok).

- [ ] **Step 4: Baseline-Inspektion (Beleg, dass 12pt vorliegt)**

Run:
```
python D:\Dokumente\code\sumatra-pdf-editor\spike\inspect_ap.py D:\Dokumente\code\sumatra-pdf-editor\spike\overflow-form.pdf
```
Expected: Ausgabe enthält `12.0` (reportlabs Vorgabe). Nach der Fit-Implementierung (Task 2) wird derselbe Check auf der **in SumatraPDF gespeicherten** Datei eine kleinere Größe zeigen.

- [ ] **Step 5: Commit**

```
git add spike/make_overflow_form.py spike/inspect_ap.py spike/overflow-form.pdf
git commit -m "test: multiline overflow form fixture + AP font-size inspector"
```

---

## Task 1: Sichtbarer Scrollbalken im mehrzeiligen Inline-Editor

**Files:**
- Modify: `src/Canvas.cpp` (multiline-Style beim Erzeugen des EDIT-Controls, ~Z. 1668-1670)

**Interfaces:**
- Consumes: nichts aus anderen Tasks.
- Produces: nichts für andere Tasks (rein UI-lokal).

- [ ] **Step 1: `WS_VSCROLL` ergänzen**

In `src/Canvas.cpp`, im Block, der den Edit-Style für mehrzeilige Felder setzt:

```c
    if (field->isMultiline) {
        style |= ES_MULTILINE | ES_AUTOVSCROLL | WS_VSCROLL;
    }
```

(Nur `WS_VSCROLL` ergänzt; **kein** `ES_DISABLENOSCROLL` → Balken erscheint nur bei Überlauf.)

- [ ] **Step 2: Build**

```
& "C:\Program Files\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\MSBuild.exe" vs2022\SumatraPDF.sln /t:SumatraPDF /p:Configuration=Debug /p:Platform=x64 /m
```
Expected: `0 Error(s)`.

- [ ] **Step 3: Manuelle Verifikation (GUI)**

`out\dbg64\SumatraPDF.exe spike\overflow-form.pdf` öffnen. Doppelklick ins `notes`-Feld → Inline-Editor öffnet mit vorbefülltem Langtext. **Erwartung:** Rechts erscheint ein vertikaler Scrollbalken; Scrollen zeigt den gesamten Text. Zum Gegencheck ein kurzes einzeiliges Feld (falls vorhanden) prüfen → kein Balken.

- [ ] **Step 4: Commit**

```
git add src/Canvas.cpp
git commit -m "formfill: vertical scrollbar in multiline inline editor"
```

---

## Task 2: Fit-to-Height — Schrift schrumpft in `write_variable_text`

**Files:**
- Modify: `mupdf/source/pdf/pdf-appearance.c` (neue Helfer vor `write_variable_text` ~Z. 2095; Integration im multiline-Zweig ~Z. 2116-2126)

**Interfaces:**
- Consumes: bestehende statische Funktion `break_string(ctx, lang, font, size, text, &endp, maxw)` (~Z. 1833).
- Produces (datei-intern, auch von Task 3 genutzt):
  - `static int count_wrapped_lines(fz_context *ctx, fz_text_language lang, fz_font *font, float size, const char *text, float maxw);`
  - `static float fit_multiline_font_size(fz_context *ctx, fz_text_language lang, fz_font *font, float desired, const char *text, float w, float h, float lineheight_factor);`

- [ ] **Step 1: Helfer-Funktionen einfügen**

In `mupdf/source/pdf/pdf-appearance.c`, unmittelbar **vor** `write_variable_text` (vor Z. 2096) einfügen:

```c
#define FIT_MIN_SIZE 4.0f

/* Count how many lines `text` wraps into at `size` within width `maxw`.
 * Mirrors the wrapping in write_string_with_quadding without emitting. */
static int
count_wrapped_lines(fz_context *ctx, fz_text_language lang, fz_font *font,
	float size, const char *a, float maxw)
{
	const char *b;
	int lines = 0;
	while (*a)
	{
		(void) break_string(ctx, lang, font, size, a, &b, maxw);
		if (b <= a)
			break; /* safety: never seen, break_string always advances */
		lines++;
		a = b;
	}
	return lines;
}

/* Largest size in [FIT_MIN_SIZE, desired] whose wrapped lines fit in height h.
 * Never grows beyond `desired`. required_height(size) is monotonically
 * increasing in size (bigger font -> more wraps AND taller lines), so a
 * binary search yields the largest fitting size. */
static float
fit_multiline_font_size(fz_context *ctx, fz_text_language lang, fz_font *font,
	float desired, const char *text, float w, float h, float lineheight_factor)
{
	float lo, hi, best;
	int i;

	if (desired <= FIT_MIN_SIZE || text == NULL || *text == 0 || w <= 0 || h <= 0)
		return desired;

	/* Already fits at the desired size? Keep it (never grow). */
	if (count_wrapped_lines(ctx, lang, font, desired, text, w) * desired * lineheight_factor <= h)
		return desired;

	lo = FIT_MIN_SIZE;
	hi = desired;
	best = FIT_MIN_SIZE;
	for (i = 0; i < 24; i++)
	{
		float mid = (lo + hi) / 2;
		int lines = count_wrapped_lines(ctx, lang, font, mid, text, w);
		if (lines * mid * lineheight_factor <= h)
		{
			best = mid;
			lo = mid;
		}
		else
		{
			hi = mid;
		}
	}
	return best;
}
```

- [ ] **Step 2: Im multiline-Zweig von `write_variable_text` aufrufen**

In `write_variable_text` den `if (size == 0)`-Block (~Z. 2116-2126) so ergänzen, dass danach für multiline der Fit läuft. `lineheight` ist hier noch der Faktor (1.116), `w`/`h` sind bereits um `padding*2` reduziert:

```c
		if (size == 0)
		{
			if (multiline)
				size = 12;
			else
			{
				size = w / measure_string(ctx, lang, font, text);
				if (size > h)
					size = h;
			}
		}

		if (multiline)
			size = fit_multiline_font_size(ctx, lang, font, size, text, w, h, lineheight);
```

- [ ] **Step 3: Build**

```
& "C:\Program Files\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\MSBuild.exe" vs2022\SumatraPDF.sln /t:SumatraPDF /p:Configuration=Debug /p:Platform=x64 /m
```
Expected: `0 Error(s)`.

- [ ] **Step 4: Manuelle GUI-Verifikation (Edit-Pfad)**

`out\dbg64\SumatraPDF.exe spike\overflow-form.pdf`. Doppelklick ins `notes`-Feld, eine Kleinigkeit ändern, **Enter**. **Erwartung:** Das Feld zeigt nach dem Commit den **gesamten** Text in kleinerer Schrift, nichts unten abgeschnitten. Dann **Strg+Shift+S** → speichern als `spike\overflow-saved.pdf`.

- [ ] **Step 5: Objektiver AP-Check**

Run:
```
python D:\Dokumente\code\sumatra-pdf-editor\spike\inspect_ap.py D:\Dokumente\code\sumatra-pdf-editor\spike\overflow-saved.pdf
```
Expected: Die Liste enthält eine Größe **kleiner als 12.0** (z. B. ~6–9), Beleg, dass der regenerierte AP-Stream verkleinert wurde.

- [ ] **Step 6: Commit**

```
git add mupdf/source/pdf/pdf-appearance.c
git commit -m "formfill: shrink multiline text field font to fit height (write_variable_text)"
```

---

## Task 3: Fit in `layout_variable_text` spiegeln (Hit-Test/Auswahl-Konsistenz)

**Files:**
- Modify: `mupdf/source/pdf/pdf-appearance.c` (`layout_variable_text`, `if (size==0)`-Block ~Z. 2187-2197)

**Interfaces:**
- Consumes: `fit_multiline_font_size(...)` aus Task 2.
- Produces: nichts Neues; hält die Layout-Größe synchron zur gezeichneten Größe.

- [ ] **Step 1: Fit-Aufruf einfügen**

In `layout_variable_text` direkt **nach** dem `if (size == 0) {...}`-Block und **vor** `lineheight = size * lineheight;` (Z. 2199):

```c
		if (size == 0)
		{
			if (multiline)
				size = 12;
			else
			{
				size = w / measure_string(ctx, lang, font, text);
				if (size > h)
					size = h;
			}
		}

		if (multiline)
			size = fit_multiline_font_size(ctx, lang, font, size, text, w, h, lineheight);

		lineheight = size * lineheight;
```

(`w`/`h` sind in `layout_variable_text` ebenfalls bereits um `padding*2` reduziert; `lineheight` ist noch der Faktor.)

- [ ] **Step 2: Build**

```
& "C:\Program Files\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\MSBuild.exe" vs2022\SumatraPDF.sln /t:SumatraPDF /p:Configuration=Debug /p:Platform=x64 /m
```
Expected: `0 Error(s)`.

- [ ] **Step 3: Manuelle GUI-Verifikation (Auswahl)**

`out\dbg64\SumatraPDF.exe spike\overflow-form.pdf`. Im (nicht editierten) `notes`-Feld mit der Maus über den Text streichen, um Text zu markieren. **Erwartung:** Die Auswahl-Hervorhebung liegt auf den tatsächlich gezeichneten (geschrumpften) Zeilen, nicht versetzt. (Kosmetische Konsistenz; kein Absturz.)

- [ ] **Step 4: Commit**

```
git add mupdf/source/pdf/pdf-appearance.c
git commit -m "formfill: mirror multiline font fit in layout_variable_text"
```

---

## Task 4: Appearance-Resynthese beim Laden erzwingen (nie editierte Felder)

**Files:**
- Modify: `mupdf/include/mupdf/pdf/document.h` (Flag im `pdf_document`-Struct, nach `int resynth_required;` Z. 542)
- Modify: `mupdf/include/mupdf/pdf/form.h` (öffentlicher Prototyp, nach `pdf_reset_form` ~Z. 154)
- Modify: `mupdf/source/pdf/pdf-form.c` (Implementierung)
- Modify: `mupdf/source/pdf/pdf-annot.c` (`pdf_load_annots`, ~Z. 402-415)
- Modify: `src/EngineMupdf.cpp` (`FinishLoading`, nach der `if (!pdfdoc)`-Guard ~Z. 2515)

**Interfaces:**
- Consumes: `write_variable_text`-Fit aus Task 2 (greift bei der erzwungenen Regeneration).
- Produces: `void pdf_force_synthetic_appearances(fz_context *ctx, pdf_document *doc, int enable);` und das In-Memory-Feld `int force_synthetic_appearances;` auf `pdf_document`.

- [ ] **Step 1: Flag ins `pdf_document`-Struct**

In `mupdf/include/mupdf/pdf/document.h`, direkt nach `int resynth_required;` (Z. 542):

```c
	int resynth_required;
	int force_synthetic_appearances; /* fork: force local AP resynth of multiline text widgets on load */
```

- [ ] **Step 2: Öffentlicher Prototyp**

In `mupdf/include/mupdf/pdf/form.h`, nach `void pdf_reset_form(...)` (~Z. 154):

```c
/*
	Force local (non-persisted) appearance resynthesis of multiline text
	widgets when their page is loaded. Makes the auto-shrink apply to fields
	that are never edited. Does NOT mark the document as modified.
*/
void pdf_force_synthetic_appearances(fz_context *ctx, pdf_document *doc, int enable);
```

- [ ] **Step 3: Implementierung in `pdf-form.c`**

Am Ende von `mupdf/source/pdf/pdf-form.c` (oder neben `pdf_update_open_pages`) einfügen:

```c
void pdf_force_synthetic_appearances(fz_context *ctx, pdf_document *doc, int enable)
{
	if (doc)
		doc->force_synthetic_appearances = enable;
}
```

- [ ] **Step 4: `pdf_load_annots` erweitern**

In `mupdf/source/pdf/pdf-annot.c`, im Block ab Z. 402. Das bestehende `NeedAppearances`-Verhalten **unverändert** lassen und einen `else if`-Zweig für das Force-Flag ergänzen, der nur mehrzeilige Text-Widgets lokal markiert:

```c
	if (page->annots || page->widgets)
	{
	page->doc->resynth_required = 1;

		if (pdf_need_appearances(ctx, page->doc))
		{
			pdf_annot *widget;
			for (widget = page->widgets; widget; widget = widget->next)
			{
				// request local only resynthesis
				widget->needs_new_local_ap = 1;
			}
		}
		else if (page->doc->force_synthetic_appearances)
		{
			pdf_annot *widget;
			for (widget = page->widgets; widget; widget = widget->next)
			{
				if (pdf_widget_type(ctx, widget) != PDF_WIDGET_TYPE_TEXT)
					continue;
				if (pdf_field_flags(ctx, widget->obj) & PDF_TX_FIELD_IS_MULTILINE)
					widget->needs_new_local_ap = 1; /* local: not persisted, no dirty */
			}
		}
	}
```

(`pdf_widget_type`, `pdf_field_flags`, `PDF_TX_FIELD_IS_MULTILINE` sind in `mupdf/pdf/form.h` öffentlich. `pdf_field_flags` liest den vererbbaren `Ff`-Wert.)

- [ ] **Step 5: Aufruf in `FinishLoading`**

In `src/EngineMupdf.cpp`, direkt nach der `if (!pdfdoc) { ... return true; }`-Guard (~Z. 2515), vor `ScopedCritSec scope(&docLock);`:

```c
    if (!pdfdoc) {
        FinishNonPDFLoading(this);
        return true;
    }

    // fork: make multiline text fields auto-shrink to fit even when never
    // edited. Forces local (non-persisted) AP resynthesis on page load;
    // does not mark the document as modified, so no spurious save prompt.
    pdf_force_synthetic_appearances(ctx, pdfdoc, 1);

    ScopedCritSec scope(&docLock);
```

- [ ] **Step 6: Build**

```
& "C:\Program Files\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\MSBuild.exe" vs2022\SumatraPDF.sln /t:SumatraPDF /p:Configuration=Debug /p:Platform=x64 /m
```
Expected: `0 Error(s)`.

- [ ] **Step 7: Manuelle GUI-Verifikation (Force-Load + kein Save-Prompt)**

1. **Frisch** generierte `spike\overflow-form.pdf` öffnen (mit langem Vorgabewert, vorher **nicht** in Sumatra gespeichert). **Ohne** Editieren ansehen → **Erwartung:** Der gesamte Vorgabetext ist sichtbar (geschrumpft), nicht abgeschnitten.
2. Über Datei→Drucken auf einen PDF-Drucker (oder Microsoft Print to PDF) drucken → im Ergebnis ist der gesamte Text enthalten.
3. Fenster schließen **ohne** zu editieren → **Erwartung:** **Kein** „Änderungen speichern?"-Dialog.
4. Gegencheck: Echtes Kundendokument `..\Zielformulierung_sovdai-mon01.pdf` öffnen → mehrzeiliger Inhalt vollständig sichtbar; Druck vollständig.

- [ ] **Step 8: Commit**

```
git add mupdf/include/mupdf/pdf/document.h mupdf/include/mupdf/pdf/form.h mupdf/source/pdf/pdf-form.c mupdf/source/pdf/pdf-annot.c src/EngineMupdf.cpp
git commit -m "formfill: force local AP resynth of multiline text fields on load"
```

---

## Self-Review (Plan vs. Spec)

- **Z1 Scrollbalken** → Task 1. ✓
- **Z2 Schrumpfen, Obergrenze /DA, nur kleiner** → Task 2 (`fit_multiline_font_size`, Cap = `size`/12, Floor 4). ✓
- **Z3 Bildschirm + Druck** → Task 2 über gemeinsamen AP-Stream; `layout`-Spiegelung Task 3. ✓
- **Z4 Force-on-load, kein Save-Prompt** → Task 4 (`needs_new_local_ap`, kein `MarkNotificationAsModified`). ✓
- **Nicht-Ziele** (einzeilig/Comb, Vergrößern, Druck-Sonderpfad) eingehalten — Fit nur im multiline-Zweig, Cap = desired.
- **Platzhalter:** keine TBD/TODO; vollständiger Code in allen Code-Steps.
- **Typkonsistenz:** `fit_multiline_font_size`/`count_wrapped_lines`-Signaturen identisch in Task 2 (Definition) und Task 3 (Aufruf); `pdf_force_synthetic_appearances`-Signatur identisch in Steps 2/3/5.

## Reihenfolge & Abhängigkeiten

Task 0 → 1 → 2 → 3 → 4. Task 3 und 4 hängen an Task 2 (Fit-Funktion). Task 1 ist unabhängig und kann zuerst als schneller sichtbarer Gewinn laufen.
