# Design: Mehrzeilige Formularfelder — Scrollbalken im Editor & passgenauer Druck

- **Datum:** 2026-06-17
- **Branch:** `feature/formfill`
- **Status:** Entwurf zur Review
- **Kontext:** SumatraPDF-Fork (THEORG), Form-Fill-Initiative. Auslöser: eine
  Formular-PDF (`Zielformulierung_sovdai-mon01.pdf`) mit einem mehrzeiligen
  Textfeld, das sehr viel Text aufnehmen soll.

## Problem

Bei einem mehrzeiligen AcroForm-Textfeld mit viel Inhalt treten zwei Probleme auf:

1. **Editor:** Beim Bearbeiten zeigt das Inline-Eingabefeld keinen sichtbaren
   Scrollbalken. Man kann zwar per Tastatur/Mausrad scrollen, sieht aber nicht,
   dass und wie viel Text außerhalb des sichtbaren Bereichs liegt.
2. **Anzeige/Druck:** Passt der Text nicht in die Feldhöhe, schneidet mupdf die
   überlaufenden Zeilen ab — auf dem Bildschirm **und** im Druck geht Text
   verloren.

## Ziele

- **Z1:** Mehrzeiliger Inline-Editor bekommt einen vertikalen Scrollbalken, der
  erscheint, sobald der Text höher als das Feld ist.
- **Z2:** Beim Erzeugen des Appearance-Streams eines mehrzeiligen Textfelds wird
  die Schriftgröße automatisch so weit verkleinert, dass **aller** Text in die
  Feldhöhe passt. Verkleinert wird **nur** — nie über die im Feld definierte
  Soll-Größe (`/DA`) hinaus.
- **Z3:** Die Verkleinerung wirkt **überall** (Bildschirm + Druck), da mupdf nur
  einen gemeinsamen Appearance-Stream pro Feld nutzt.
- **Z4:** Die Verkleinerung greift auch für Felder, die in dieser Sitzung **nicht**
  editiert wurden (z. B. bereits vorbefüllte PDFs, die nur geöffnet und gedruckt
  werden) — durch erzwungene Appearance-Regeneration beim Laden.

## Nicht-Ziele (YAGNI)

- Keine horizontale Verkleinerung/Anpassung für einzeilige oder Comb-Felder.
  (Einzeilige Auto-Size-Felder passen sich in mupdf bereits an die Breite an;
  einzeilige Felder mit fester Größe sind nicht Teil dieses Auslösers.)
- Kein Vergrößern der Schrift über die `/DA`-Größe hinaus.
- Kein druck-spezifischer Sonderpfad (bewusst verworfen — siehe „Datenfluss").
- Keine Änderung an der Editor-Schriftgröße (bleibt bei 15 px @ 100 % Zoom,
  bewusst entkoppelt von `/DA`, siehe `Canvas.cpp:FormEditorFontSizePx`).

## Verifizierte Code-Grundlagen

Alle folgenden Fakten wurden im aktuellen Stand von `feature/formfill` geprüft:

- **Inline-Editor:** `src/Canvas.cpp` (~Z. 1664-1670) erzeugt für mehrzeilige
  Felder ein `WC_EDITW` mit `ES_MULTILINE | ES_AUTOVSCROLL`, aber **ohne**
  `WS_VSCROLL` → kein sichtbarer Balken.
- **Appearance-Erzeugung:** `mupdf/source/pdf/pdf-appearance.c`,
  `write_variable_text()` (~Z. 2096). Der multiline-Zweig (~Z. 2116-2126) setzt
  bei Auto-Size schlicht `size = 12` und macht **kein** Fit-to-Height. Zeilen-
  umbruch via `write_string_with_quadding()` → `break_string()` (~Z. 1833);
  überlaufende Zeilen werden unterhalb der Box gezeichnet und beim Rendern
  abgeschnitten. Per-Zeilen-Vorschub = `size * lineheight`, multiline-Faktor
  `1.116` (Aufrufstelle ~Z. 2753-2756).
- **Parallelfunktion:** `layout_variable_text()` (~Z. 2174) enthält dieselbe
  `size==0 → 12`-Logik und dient dem Hit-Test/der Textauswahl im Feld.
- **Regenerations-Kette:** `pdf_update_page()` (`pdf-form.c:613`) läuft bei jeder
  Render-Operation (`pdf-run.c` ruft es in `pdf_run_page_widgets_*`), ist aber
  durch `doc->resynth_required || doc->recalculate` gegated und regeneriert ein
  Widget nur, wenn dessen `needs_new_ap`/`needs_new_local_ap` gesetzt ist.
- **NeedAppearances-Mechanik:** `pdf_load_annots()` (`pdf-annot.c:396-419`) setzt
  pro Seite `doc->resynth_required = 1` und — falls `NeedAppearances` im AcroForm
  gesetzt ist — `widget->needs_new_local_ap = 1` für **jedes** Widget. Der
  `needs_new_local_ap`-Pfad regeneriert in einen **lokalen, nicht-persistierten**
  xref-Layer (`pdf_set_annot_resynthesised` löscht das Flag nur bei
  `local_xref_nesting == 0`, `pdf-annot.c:484-493`).
- **Render-Pfad:** `EngineMupdf::RenderPage` (`EngineMupdf.cpp:3186`) ruft
  `pdf_run_page_contents_*` **und** `pdf_run_page_widgets_*` (Z. 3304-3305) — für
  Bildschirm und Druck derselbe Pfad. Widgets werden also gedruckt, und die
  Regeneration läuft dabei.
- **„Geändert"-Status:** `EngineMupdfHasUnsavedAnnotations` (`EngineMupdf.cpp:4356`)
  stützt sich **ausschließlich** auf `epdf->modifiedAnnotations`; der
  `pdf_has_unsaved_changes()`-Zweig ist `#if 0` deaktiviert (Z. 4361-4373).
  `modifiedAnnotations` wird nur über `MarkNotificationAsModified` gesetzt
  (Z. 4468). **Konsequenz:** Eine erzwungene *lokale* Resynthese ohne Aufruf von
  `MarkNotificationAsModified` löst keinen Save-Prompt aus.

## Lösung

### Teil 1 — Sichtbarer Scrollbalken (Z1)

In `src/Canvas.cpp`, beim Erzeugen des Edit-Controls für mehrzeilige Felder, den
Style um `WS_VSCROLL` ergänzen:

```c
if (field->isMultiline) {
    style |= ES_MULTILINE | ES_AUTOVSCROLL | WS_VSCROLL;
}
```

- **Verhalten:** Standard-`EDIT` zeigt den Balken nur, wenn der Inhalt höher als
  das Feld ist (kein `ES_DISABLENOSCROLL` → bei kurzem Text kein störender Balken).
- Greift ausschließlich im Bearbeiten-Modus. Keine Auswirkung auf Commit-Pfad
  (`FormEditCommit`) oder Editor-Schriftgröße.

### Teil 2 — Passgenaue Schrift (Z2/Z3)

**Neue Hilfsfunktion** in `pdf-appearance.c` (genutzt von beiden Stellen, damit
Zeichnung und Hit-Test synchron bleiben — Single Source of Truth):

```c
// Zeilenzahl beim Umbruch für gegebene Größe (spiegelt
// write_string_with_quadding ohne zu zeichnen).
static int count_wrapped_lines(fz_context *ctx, fz_text_language lang,
                               fz_font *font, float size,
                               const char *text, float maxw);

// Größte Größe <= desired, bei der alle umbrochenen Zeilen in h passen.
// Untergrenze FIT_MIN_SIZE; nie größer als desired ("nur kleiner").
static float fit_multiline_font_size(fz_context *ctx, fz_text_language lang,
                                     fz_font *font, float desired,
                                     const char *text, float w, float h,
                                     float lineheight_factor);
```

**`fit_multiline_font_size` — Algorithmus:**

- Fit-Bedingung für eine Größe `s`:
  `count_wrapped_lines(s) * s * lineheight_factor <= h`
  (`w`/`h` sind bereits um `padding*2` reduziert, wie in `write_variable_text`).
- `required_height(s)` ist **monoton steigend** in `s` (größere Schrift →
  breitere Glyphen → mehr Umbrüche **und** höhere Zeilen). Daher **Binärsuche**
  im Intervall `[FIT_MIN_SIZE, desired]` (~20 Iterationen) nach der größten
  passenden Größe.
- `FIT_MIN_SIZE = 4.0f` (pt). Passt der Text selbst bei `FIT_MIN_SIZE` nicht
  (z. B. sehr viele harte Zeilenumbrüche), wird auf `FIT_MIN_SIZE` geklemmt und
  Restüberlauf akzeptiert (unter dieser Größe wäre Text ohnehin unleserlich).
- Leerer Text → `desired` unverändert zurück.

**Integration in `write_variable_text` (multiline-Zweig):**

```c
float desired = size;
if (desired == 0) {
    if (multiline) desired = 12;   // bisheriger Default = Obergrenze bei Auto-Size
    else { /* bisherige Breiten-Fit-Logik unverändert */ }
}
if (multiline) {
    desired = fit_multiline_font_size(ctx, lang, font, desired, text, w, h, lineheight);
}
size = desired;
lineheight = size * lineheight;   // ab hier unverändert
```

- **Obergrenze:** `desired` = `/DA`-Größe falls > 0, sonst der bisherige
  Auto-Default `12`. Damit wird die Schrift **nie** „beliebig groß".
- `lineheight` ist an dieser Stelle noch der Faktor (`1.116`), wird erst danach
  mit `size` multipliziert — passt zur Fit-Berechnung.

**Spiegelung in `layout_variable_text`:** Dieselbe `fit_multiline_font_size`-
Berechnung anwenden, damit Caret-/Auswahl-Koordinaten zu den gezeichneten Zeilen
passen.

### Teil 3 — Regeneration beim Laden erzwingen (Z4)

Damit auch nie-editierte Felder beim Anzeigen/Drucken schrumpfen, muss der
Appearance-Stream beim Laden neu erzeugt werden — ohne das Dokument als „geändert"
zu markieren und ohne etwas zu persistieren.

**Mechanismus:** Ein neues, rein **In-Memory** Doku-Flag, das den bestehenden
`NeedAppearances`-Pfad in `pdf_load_annots` mitnutzt (deckt **lazy** geladene
Seiten automatisch ab):

1. In `pdf_document` ein Feld `int force_synthetic_appearances;` ergänzen
   (`pdf-imp.h`), plus öffentlicher Setter
   `void pdf_force_synthetic_appearances(fz_context *ctx, pdf_document *doc, int enable);`
   (`mupdf/pdf/form.h` o. ä. + Implementierung in `pdf-form.c`). Das Flag wird
   **nie** geschrieben/gespeichert.
2. In `pdf_load_annots` das bestehende `NeedAppearances`-Verhalten
   **unverändert** lassen (markiert weiterhin alle Widgets, falls der echte
   `/NeedAppearances`-Flag gesetzt ist). **Zusätzlich** einen eigenen Zweig für
   `doc->force_synthetic_appearances` ergänzen, der `needs_new_local_ap = 1`
   **nur für mehrzeilige Text-Widgets** setzt (Feldtyp Text +
   `Ff & PDF_TX_FIELD_IS_MULTILINE`), um Autor-Appearances anderer Widget-Typen
   nicht unnötig zu überschreiben. Die beiden Zweige bleiben getrennt, damit die
   Upstream-Semantik von `/NeedAppearances` erhalten bleibt.
3. In `EngineMupdf::FinishLoading` (`EngineMupdf.cpp:2485`), nachdem `pdfdoc`
   gesetzt ist und **bevor** Seiten gerendert werden,
   `pdf_force_synthetic_appearances(ctx, pdfdoc, 1)` aufrufen.

**Warum kein Save-Prompt:** Schritt 2 nutzt `needs_new_local_ap` (lokaler xref,
nicht persistiert) und ruft **nicht** `MarkNotificationAsModified` →
`modifiedAnnotations` bleibt `false` → `EngineMupdfHasUnsavedAnnotations` bleibt
`false` → `EngineMupdfSaveUpdated` bricht früh ab (Z. 4141). Beim Schließen
erscheint kein „Speichern?"-Dialog.

## Datenfluss

```
Editieren eines Felds:
  Klick → Inline-EDIT (jetzt mit WS_VSCROLL) → Commit
    → pdf_set_text_field_value → pdf_update_annot
    → write_variable_text (mit Fit) → lokaler AP-Stream
    → RenderCache-Invalidierung (bestehend) → Screen zeigt geschrumpft
    → Druck nutzt denselben AP → geschrumpft

Laden + Drucken ohne Editieren:
  FinishLoading → pdf_force_synthetic_appearances(doc, 1)
    → (lazy) pdf_load_annots pro Seite setzt needs_new_local_ap an
      mehrzeiligen Text-Widgets, resynth_required = 1
    → RenderPage / Druck → pdf_run_page_widgets → pdf_update_page
      → pdf_update_annot → write_variable_text (mit Fit) → lokaler AP
    → kein modifiedAnnotations → kein Save-Prompt
```

Ein druck-spezifischer Pfad ist unnötig, weil Bildschirm und Druck über
`RenderPage` denselben (regenerierten) Appearance-Stream nutzen.

## Edge Cases

| Fall | Verhalten |
|------|-----------|
| Text passt bei `/DA`-Größe | Keine Verkleinerung; Größe = `/DA`. |
| Auto-Size-Feld (`/DA` = 0), multiline | Obergrenze = `12`; schrumpft bei Bedarf. |
| Überlauf selbst bei `FIT_MIN_SIZE` | Klemmen auf `FIT_MIN_SIZE`, Restüberlauf akzeptiert. |
| Leeres Feld | Keine Änderung. |
| Harte Zeilenumbrüche (`\n`) | Werden als Zeilen mitgezählt (Floor der Zeilenzahl). |
| Einzeilig / Comb | Unverändert (außerhalb des Scopes). |
| Nicht-Text-Widgets (Checkbox etc.) | Werden beim Force-Load **nicht** resynthetisiert. |

## Testplan

- **Manuell (Hauptnachweis):** `Zielformulierung_sovdai-mon01.pdf` öffnen.
  - Editor: Ins mehrzeilige Feld klicken, viel Text → Scrollbalken erscheint;
    bei kurzem Text kein Balken.
  - Anzeige: Nach Commit ist der gesamte Text sichtbar (geschrumpft), nichts
    abgeschnitten.
  - Druck: In Datei/PDF drucken → gesamter Text enthalten.
  - Force-Load: PDF mit vorbefülltem, überlangem Feld öffnen und **ohne**
    Editieren drucken → Text geschrumpft. Beim Schließen **kein** Save-Prompt.
- **Regression:** Einzeilige Felder, Checkboxen, Radios, Combos unverändert
  (Appearance + Save-Verhalten).
- **Grenzfall:** Extrem langes Feld → Schrift an `FIT_MIN_SIZE` geklemmt, kein
  Absturz/Endlosschleife (Binärsuche terminiert).

## Risiken & bekannte Grenzen

- **Autor-Appearance vs. Regeneration:** Force-Load regeneriert mehrzeilige
  Text-Appearances mit mupdfs Generator; minimale Abweichungen zur Autor-
  Appearance (Font-Substitution, Spacing) sind möglich. Auf Text-Widgets begrenzt,
  um Schaden klein zu halten.
- **Performance:** Fit = Binärsuche (~20 Iter.) × `count_wrapped_lines`
  (O(Textlänge)) je Regeneration. Für typische Formulare vernachlässigbar.
- **mupdf-Core-Änderung:** `pdf-appearance.c`, `pdf-form.c`, `pdf-annot.c` und ein
  `pdf_document`-Feld werden direkt im vendorten mupdf editiert — in dieser Fork
  der etablierte Weg (die `ext/_patches` betreffen andere Libs). Beim nächsten
  mupdf-Upstream-Merge nachzuziehen.
- **Editor- vs. Render-Schrift:** Im Editor bleibt die Schrift bei 15 px
  (mit Scrollbalken lesbar), während Anzeige/Druck geschrumpft sind. Bewusst —
  der Editor soll lesbar bleiben, nicht auf Unleserlichkeit schrumpfen.

## Betroffene Dateien

- `src/Canvas.cpp` — `WS_VSCROLL` für mehrzeilige Felder.
- `mupdf/source/pdf/pdf-appearance.c` — `count_wrapped_lines`,
  `fit_multiline_font_size`, Integration in `write_variable_text` und
  `layout_variable_text`.
- `mupdf/source/pdf/pdf-annot.c` — `pdf_load_annots`-Bedingung + selektives
  Markieren mehrzeiliger Text-Widgets.
- `mupdf/source/pdf/pdf-form.c` — `pdf_force_synthetic_appearances` Implementierung.
- `mupdf/include/mupdf/pdf/*.h` + `pdf-imp.h` — Flag-Feld + öffentlicher Prototyp.
- `src/EngineMupdf.cpp` — Aufruf in `FinishLoading`.
