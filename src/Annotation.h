/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

// TODO: not quite happy how those functions are split among
// Annotation.cpp, EngineMupdf.cpp and EditAnnotations.cpp

// for fast conversions, must match the order of pdf_annot_type enum in annot.h
enum class AnnotationType {
    Text,
    Link,
    FreeText,
    Line,
    Square,
    Circle,
    Polygon,
    PolyLine,
    Highlight,
    Underline,
    Squiggly,
    StrikeOut,
    Redact,
    Stamp,
    Caret,
    Ink,
    Popup,
    FileAttachment,
    Sound,
    Movie,
    RichMedia,
    Widget,
    Screen,
    PrinterMark,
    TrapNet,
    Watermark,
    ThreeD,
    Projection,
    Last = Projection,
    Unknown = -1
};

enum class AnnotationChange {
    Add,
    Remove,
    Modify,
};

class EngineMupdf;
extern "C" struct pdf_annot;

extern const char* gAnnotationTextIcons;

// an user annotation on page
// It abstracts over pdf_annot so that we don't have to
// inlude mupdf to include Annotation
struct Annotation {
    // common to both smx and pdf
    AnnotationType type = AnnotationType::Unknown;
    int pageNo = -1;

    // in page coordinates
    RectF bounds = {};

    EngineMupdf* engine = nullptr;
    pdf_annot* pdfannot = nullptr; // not owned

    Annotation() = default;
    ~Annotation();
};

struct AnnotCreateArgs {
    AnnotationType annotType = AnnotationType::Unknown;
    // the following are set depending on type of the annotation
    ParsedColor col;
    // bgCol for free text
    ParsedColor bgCol;
    // interior color (fill) for shapes like Square, Circle, Line
    ParsedColor interiorCol;
    // opacity for free text, 0-100, 0-fully transparent (invisible), 100-fully opaque
    // if 100 we don't actually set it (it's the default)
    int opacity = 100;
    bool copyToClipboard = false;
    // for free text, < 0 means not given
    int textSize = -1;
    // for free text, < 0 means not given
    int borderWidth = -1;
    bool setContentToSelection = false;
    TempStr content = nullptr;
};

int PageNo(Annotation*);
RectF GetBounds(Annotation*);
RectF GetRect(Annotation*);
void SetRect(Annotation*, RectF);
void SetQuadPointsAsRect(Annotation*, const Vec<RectF>&);

// Form-field (AcroForm widget) read/edit model.
//
// In MuPDF, widgets are a sibling iterator to ordinary annotations
// (pdf_first_widget / pdf_next_widget). Sumatra's pi->annotations
// vec only holds pdf_first_annot results, so widgets are absent there
// and GetAnnotationAtPos can't see them — this module is the entry
// point for everything form-related.

class EngineBase;
class EngineMupdf;

// Widget kinds. Numeric values match MuPDF's pdf_widget_type enum but
// are restated so callers don't need to include mupdf headers.
enum class FormFieldType : int {
    Unknown = 0,
    PushButton = 1,
    Checkbox = 2,
    Combobox = 3,
    Listbox = 4,
    Radiobutton = 5,
    Signature = 6,
    Text = 7,
};

struct FormFieldInfo {
    pdf_annot* widget = nullptr;     // not owned (lifetime tied to engine)
    int pageNo = -1;
    FormFieldType type = FormFieldType::Unknown;
    int flags = 0;                   // pdf_field_flags()
    bool isReadOnly = false;
    bool isMultiline = false;        // text only
    bool isPassword = false;         // text only
    int maxLen = 0;                  // text only, 0 = unlimited
    RectF bounds = {};               // in page coordinates
    char* name = nullptr;            // dotted field path (owned)
    char* value = nullptr;           // current value snapshot (owned, may be null)
    Vec<char*> options;              // choice exportvalues (each owned)
    // Font size declared in the widget's /DA (default appearance), in PDF
    // points. 0 if /DA didn't carry a usable size. The inline editor uses
    // this + 1pt to roughly match surrounding label text.
    float defaultFontPt = 0.0f;

    FormFieldInfo() = default;
    ~FormFieldInfo();
};

// Enumerate every widget on the given page. Caller owns the returned
// vec and each FormFieldInfo*; free with FreeFormFields.
Vec<FormFieldInfo*>* EnumerateFormFields(EngineBase* engine, int pageNo);
void FreeFormFields(Vec<FormFieldInfo*>* fields);

// Cached read-only enumeration. Builds the page's widget list on first call
// and reuses it until invalidated. Returned vec is NOT owned by the caller —
// do not delete the entries. Returns nullptr on failure.
//
// Callers that mutate widgets (or run any code that does) must call
// InvalidateFormFieldCacheForPage before relying on stale pointers, otherwise
// the cached FormFieldInfo* may point to freed memory after MuPDF
// regenerates appearances.
const Vec<FormFieldInfo*>* GetCachedFormFields(EngineBase* engine, int pageNo);
void InvalidateFormFieldCacheForPage(EngineBase* engine, int pageNo);
void InvalidateFormFieldCacheAll(EngineBase* engine);

// Return the topmost widget whose bbox contains (pageX, pageY), or nullptr.
// Caller owns the result. Hit-test order matches MuPDF's iteration order.
FormFieldInfo* FindFormFieldAt(EngineBase* engine, int pageNo, float pageX, float pageY);

// Apply a new text value to a text widget. Returns false for non-text
// widgets, read-only widgets, or mupdf errors. Caller is responsible
// for invalidating the render cache for field->bounds afterwards.
bool SetFormFieldTextValue(EngineBase* engine, FormFieldInfo* field, const char* newValue);

// Find the next/previous editable text widget after `currentWidget` in the
// document's natural page order. direction=+1 forward, direction=-1 back.
// pageCount is the document page count. Returns an owned FormFieldInfo* or
// nullptr if there are no more text widgets in the chosen direction.
FormFieldInfo* FindAdjacentEditableTextField(EngineBase* engine, int pageCount,
                                             int currentPageNo, pdf_annot* currentWidget,
                                             int direction);

// Toggle a checkbox or set a radio button on. Returns false for other types.
bool ToggleFormFieldCheckbox(EngineBase* engine, FormFieldInfo* field);

// Reset every form field in the document to its default value (PDF /DV).
// Returns true on success.
bool ResetFormDocument(EngineBase* engine);

// Select an option in a combo/listbox. value is the export value (one of
// field->options). Returns false for other widget types.
bool SetFormFieldChoiceValue(EngineBase* engine, FormFieldInfo* field, const char* exportValue);
// Vec<Annotation*> FilterAnnotationsForPage(Vec<Annotation*>* annots, int pageNo);

// EditAnnotations.cpp
const char* Author(Annotation*);
time_t ModificationDate(Annotation*);
int PopupId(Annotation*); // -1 if not exist
TempStr AnnotationReadableNameTemp(AnnotationType tp);
AnnotationType Type(Annotation*);

const char* DefaultAppearanceTextFont(Annotation*);
PdfColor DefaultAppearanceTextColor(Annotation*);
int DefaultAppearanceTextSize(Annotation*);
TempStr Contents(Annotation*);
PdfColor GetColor(Annotation*);      // kColorUnset if no color
PdfColor InteriorColor(Annotation*); // kColorUnset if no color
int Quadding(Annotation*);
int BorderWidth(Annotation*);
const char* IconName(Annotation*); // empty() if no icon
int Opacity(Annotation*);
void GetLineEndingStyles(Annotation*, int* start, int* end);

void SetDefaultAppearanceTextFont(Annotation*, const char*);
void SetDefaultAppearanceTextSize(Annotation*, int);
void SetDefaultAppearanceTextColor(Annotation*, PdfColor);
bool SetContents(Annotation*, const char*);
bool SetColor(Annotation*, PdfColor);
bool SetInteriorColor(Annotation*, PdfColor);
bool SetQuadding(Annotation*, int);
void SetBorderWidth(Annotation*, int);
void SetOpacity(Annotation*, int);
void SetIconName(Annotation*, const char*);
void SetLineEndStyles(Annotation*, int end);
void SetLineStartStyles(Annotation*, int start);

void DeleteAnnotation(Annotation*);
bool AnnotationCanBeMoved(AnnotationType);
bool AnnotationCanBeResized(AnnotationType);
bool AnnotationSupportsColor(AnnotationType);
bool AnnotationSupportsBorder(AnnotationType);
bool AnnotationSupportsInteriorColor(AnnotationType);

AnnotationType CmdIdToAnnotationType(int cmdId);
