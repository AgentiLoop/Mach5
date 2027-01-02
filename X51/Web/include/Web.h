// X51's own web engine: reads HTML and style sheets, lays a page out and draws it.
//
// It knows nothing of X51 itself, so the tests run the same source on the Mac. A program has one
// page at a time; Main.c is that program.
#ifndef WEB_H
#define WEB_H

#include <stddef.h>
#include <stdint.h>

// MARK: Memory and text (Text.c). There is always memory: without any the program ends, and the
// Browser, which is another one, says so.

typedef struct Pool { struct PoolPiece *pieces; int pieceCount; } Pool;     // things that are given up together
void *takeFromPool(Pool *pool, size_t byteCount);           // cleared
char *copyToPool(Pool *pool, const char *text, size_t length);
void emptyPool(Pool *pool);

typedef struct { char *bytes; size_t length, capacity; } Buffer;    // always a zero byte after it, which does not count
void addToBuffer(Buffer *buffer, const void *bytes, size_t count);
void addCharacter(Buffer *buffer, unsigned character);      // as UTF-8
void freeBuffer(Buffer *buffer);
void reserveBuffer(Buffer *buffer, size_t length);          // room for that many bytes in all
// Room for one more in a list of `count` things; the list, perhaps elsewhere.
void *growList(void *list, int count, size_t size);

unsigned nextCharacter(const char **text);                  // of UTF-8; what is wrong becomes U+FFFD
int isAmong(const char *word, const char *words);           // words with spaces between
int isSameWord(const char *left, const char *right);        // large and small letters are the same
int isBlank(char character);                                // the spaces HTML and CSS know
// For titles: Meridian's fonts have only ASCII. Ends with a zero byte.
void writePlainText(const char *text, char *plain, size_t capacity);

// What a data: address has in itself, whichever way it is written. 0: it is not one.
int decodeInside(const char *address, Buffer *bytes);

// Where `reference` leads from `base`, written out. 0 when it cannot be an address.
int resolveAddress(const char *base, const char *reference, char *address, size_t capacity);

// MARK: Pictures (Bitmap.c, Png.c, Jpeg.c, Webp.c, and Images.c and Drawing.c for those of a document)

typedef struct {
    int width, height;              // the picture's own
    int columns, rows;              // as it is kept, which is less if it is very large
    int isOpaque;
    uint32_t *pixels;               // 0xAARRGGBB, the colors weakened by alpha
} Bitmap;
int readBitmap(const uint8_t *bytes, size_t length, Bitmap *bitmap);    // PNG, JPEG, GIF or WebP; 0: it cannot be read
void freeBitmap(Bitmap *bitmap);
uint32_t *resizedPixels(const Bitmap *bitmap, int width, int height);   // to be freed; NULL: there is no memory for it

#define STOPS_ON_CANVAS 32
// A picture made of lines (SVG): an <svg> in the page, or a file that is a document of its own.
typedef struct Drawing {
    struct Document *document, *host;   // that has its elements; and the page, which fetches what it needs. The same for one in the page
    struct Node *root;
    double width, height, ratio;        // its own size; negative: it has none. ratio of width to height, 0: none
} Drawing;

enum ImageState { ImageWanted, ImageLoading, ImageHere, ImageFailed };
typedef struct Image {
    const char *address;            // where it is, or all of it, if it begins with data:
    enum ImageState state;
    Bitmap bitmap;                  // of a drawing only its size, unless it is too large to be drawn as it is shown
    Drawing *drawing;               // or NULL
    int tries;                      // to fetch it
    int asks;                       // crossorigin: its server has to say that scripts may look at it. 1: without cookies, 2: with them
    int isContent;                  // of an <img>, which shows something else if there is no picture
    int isNeeded;                   // not only by <img loading=lazy> that nobody has come near to
    int movesPage;                  // the layout will be another one when it is here
    uint32_t *shown;                // in the size it was drawn in last
    int shownWidth, shownHeight;
    struct Board *board;            // what scripts draw it with, of a <canvas>, or NULL
    struct Node *canvas;            // that <canvas>
    struct Node *video;             // that <video>, whose frames stay on the GPU
    uint32_t videoTexture;          // presentation-context texture; its publisher owns it

    int isAway;                     // a drawing whose element is not in the page any more, and which is on no list until it is again
    int isChanged, isForeign;       // isChanged: it was drawn on since it was shown; isForeign: something of another site is in it, so nobody may read it
    struct Image *next;
} Image;

// MARK: The document (Html.c)

// Names, classes and ids are kept once in a document: the same word is the same pointer, to `text`.
typedef struct Name {
    struct Name *next;
    size_t length;
    int isAsked;                    // it is that of an attribute selectors ask about
    unsigned mark;                  // of the last restyling that was about it
    int isHint;                     // of an attribute that says something about looks: 1, or -1 if not; 0: nobody has asked yet
    char text[];
} Name;
static inline Name *nameOf(const char *text) { return (Name *)(void *)(text - offsetof(Name, text)); }

typedef struct Attribute { const char *name, *value; struct Attribute *next; } Attribute;
enum NodeKind { NodeElement, NodeText };
typedef struct Spot { double x, y, width, height; int isKnown, isBlock; } Spot;     // isKnown: 2 if it is a place in the window, not on the page
typedef struct Node {
    enum NodeKind kind;
    const char *name;               // of an element, in small letters
    const char *text;               // of a text
    const char *comment;            // it is no text but a comment, and `text` is empty; or NULL
    Attribute *attributes;
    const char *identity;           // its id, or NULL
    const char **classes;
    int classCount, classRoom;
    struct Node *parent, *first, *last, *previous, *next;
    struct Style *style;
    struct Node *generated[2];      // what style sheets put before and after its contents; there if it has a style
    // For the layout:
    double top;                     // where it is on the page, once laid out; negative: not known
    enum { NotMeasured, IsMeasured, BeingMeasured } measured;
    double least, most;             // how wide it must be, and would like to be, with its margins
    double roomWidth, roomHeight;   // of a container, after the last layout; 0: not known
    double knownHeight;             // of its contents, for heights in percent; negative: not known
    struct Node *wrapper;           // around a text that stands on its own
    struct Clip *clip;              // what is in it is not seen outside of this
    const struct Stick *stick;      // how it stays in sight, or NULL
    struct Turned *turned;          // how it is turned, or NULL
    double shifted[2];              // how far it was moved from where it would be
    int layer;                      // what it is drawn with
    // What it was at the last layout, to see whether it, or anything in it, is another now; and what of that is still right.
    const struct Style *laidStyle;  // NULL: something about it was changed
    const char *laidText;
    struct Node *laidParent, *laidFirst, *laidNext;
    unsigned laidRound;             // of the document then
    int isRestyled, isOther;        // isOther: also if only something in it is
    int keepsWidths;                // `least` and `most` are still right
    struct LaidLines *lines;        // that it was broken into, or NULL
    Image *image;                   // that it shows, and is there instead of its contents; NULL: none
    int hasChosenImage;
    double density;                 // pixels of that to one of the page
    double scrolled, scrollRange;   // how far its contents are moved up, and can be
    struct Control *control;        // what can be typed or chosen in it; NULL: nothing
    // For scripts:
    Spot place;                     // where it is, with its borders; only looked for if pagesHaveScripts
    void *script;                   // the object they have for it, or NULL
    struct Node *contents;          // of a <template>, once they asked for it
    const char *addedRules;         // to a <style>, or NULL
    int isSpent;                    // a <script> that ran, or never will
    int isSvg;                      // it is of a drawing; its name keeps its capitals
    int isOff;                      // a sheet they switched off
    int needsStyle;                 // it has come from somewhere else
    int hasOthers;                  // other things are in it now, and that is in the document's list
    unsigned styleChange;           // what was another about its style the last time it was made again
    uint32_t around[8];             // a bit for every name of the elements around it, while styles are made
} Node;

typedef struct SheetSource {
    const char *text;               // NULL until one that is somewhere else is here
    const char *address, *media;    // address: where that is, written out; NULL: in the document, or not looked for yet
    const Node *link;               // that names it, unless another sheet does
    int tries, depth;               // how often somebody has tried to fetch it; how many sheets led to it
    int isLoading, isLost;          // isLost: the last try broke off
    int isOff, hasImports;          // hasImports: they were looked for
    int isRead, position;           // its rules are in use; which sheet it is
    const char *reference;          // what its link said when it was fetched
    struct SheetSource *next;
} SheetSource;

typedef struct ScriptFile {
    const char *address;
    enum { FileWanted, FileLoading, FileHere, FileFailed } state;
    int tries;
    char *text;
    size_t length;
    struct ScriptFile *next;
} ScriptFile;

// A font a style sheet says where to get, and for which letters.
enum FontState { FontUnused, FontWanted, FontLoading, FontHere, FontFailed };
#define FONT_ADDRESS_LIMIT 4
typedef struct WebFont {
    const char *family;             // in small letters
    int leastWeight, mostWeight, isItalic;
    const char *addresses[FONT_ADDRESS_LIMIT];      // the first that can be used is
    int addressCount, tried;
    unsigned (*ranges)[2];
    int rangeCount;                 // 0: all
    enum FontState state;
    ScriptFile source;              // as it comes
    struct FontFile *file;          // once it is here
    struct WebFont *next;
} WebFont;

#define NAME_BUCKETS 512
// What has changed about an element: something its own style is made from, a class, an id or an
// attribute with that name, what is in it, or anything, also for what comes after it.
#define CHANGED_LIMIT 200
typedef struct NodeChange { struct Node *node; const char *name; enum ChangeKind { ChangeOwn, ChangeName, ChangeContents, ChangeAny } kind; } NodeChange;
#define LOOKS_LIMIT 64
typedef struct NodeLooks NodeLooks;
typedef struct Document {
    Pool pool;                      // everything but the styles
    Pool stylePool, sheetPool;
    struct Sheets *sheetsAside;     // what was read of its sheets, while those of another document are in use; or NULL
    struct Name *names[NAME_BUCKETS];
    Node *root, *head, *body;
    const char *title;              // "" when there is none
    const char *base;               // href of <base>, or NULL
    SheetSource *sheets;            // in their order
    Pool layoutPool;                // what is only good for the last layout
    Pool linesPool;                 // the lines that are kept for the next, all from the same round
    unsigned laidRound, linesRound; // another round begins when nothing kept can be right any more
    int linePieces;                 // how much memory they took after a layout of everything
    struct { const char *address; unsigned fonts; int hasScripts; } laidWith;
    const char *address;            // that addresses in it begin from; NULL: pictures are not shown, only what is written for them
    int scale;                      // pixels to a point where it will be drawn; 0 is 1
    Image *images;                  // in the order they were found
    WebFont *fonts;
    int hasContainers;              // something goes by the size of an element
    int isOld;                      // it does not say it is HTML; some things are as they once were
    unsigned fontChange;            // counts how often there were others
    Image *drawings;                // of the <svg> elements in it, and the <canvas> ones
    int hasNewPixels, holdsFrames;  // scripts have drawn on one; the picture before has not been taken yet, so they draw no other
    int isDrawing;                  // it is the file of one
    struct Control *controls;       // in their order
    int hasCheckRules;              // styles depend on what is checked
    int hasOtherSheets, readSheets; // than those the styles were made with, which were so many
    int stylePieces;                // how much memory they took when all were made
    // What scripts have changed since the last time (see updateDocument):
    enum { ChangedNothing, ChangedSome, ChangedAll } wantsStyles;
    int asksForFonts;               // a script does, whether or not anything is shown in them
    int wantsLayout, hasMovedSheets, hasMovedControls, hasNewScripts;
    NodeChange changed[CHANGED_LIMIT];
    const Node *hovered, *pressed, *focused;    // what the pointer is over, the button is held on, and keys go to; or NULL
    int showsFocus;                 // to somebody who uses keys
    struct NodeLooks { Node *node; struct Style *old; } looks[LOOKS_LIMIT];     // that only look different now
    int looksCount;
    int hasMovement, hasAnimations; // hasMovement: things may move; else they are at once where they end
    double motionTime;              // of the last picture
    struct Moving *moving, *gone;
    int changedCount;
    unsigned version;               // another one after every change
    struct Control *looseControls;  // of elements that are not in the page now
    const char *nextAddress;        // where it leads by itself after `nextDelay` seconds (<meta http-equiv=refresh>), or NULL
    double nextDelay;
} Document;

const char *nameIn(Document *document, const char *text, size_t length);
// `charset` is what the server said, or NULL. The bytes are not needed afterwards.
Document *readDocument(const char *bytes, size_t length, const char *charset);
// The same as it comes: the document is there from the start and grows, always to the end of a tag, so in the end it is as if it had come
// at once. If it has styles by then, what is new is noted for updateStyles.
typedef struct PageReader PageReader;
PageReader *startReading(const char *charset);      // NULL: there is no memory
int readOn(PageReader *reader, const char *bytes, size_t length, int isEnd);     // whether there is anything new
Document *pageOf(const PageReader *reader);
int hasBegun(const PageReader *reader);             // there is something in it to be seen
Node *nextFound(PageReader *reader);                // <script> and <link>, each once; NULL: no more yet
void endReading(PageReader *reader);                // the document stays
Document *readDrawingFile(const char *bytes, size_t length);    // SVG; it has no styles yet
Document *readPlainText(const char *bytes, size_t length, const char *title);   // as it is
void freeDocument(Document *document);
const char *attributeOf(const Node *node, const char *name);    // NULL: it has none
Node *nodeWithIdentity(Document *document, const char *identity);
Node *linkAround(Node *node);                                   // the <a href> it is in, or NULL
Node *nodeAfter(const Node *node, const Node *root);            // the next in the document's order

void setAttribute(Document *document, Node *node, const char *name, const char *value);     // NULL: takes it away

// MARK: Changes by scripts (Html.c)

extern int pagesHaveScripts;        // that run: what is in <noscript> is not for them, and comments are kept
Node *makeElement(Document *document, const char *name);
Node *makeText(Document *document, const char *text);
Node *makeComment(Document *document, const char *text);
void insertNode(Document *document, Node *parent, Node *node, Node *before);    // from wherever it was; before NULL: at the end
void removeNode(Document *document, Node *node);
void changeText(Document *document, Node *node, const char *text, size_t length);
void changeAttribute(Document *document, Node *node, const char *name, const char *value);
void noteStyles(Document *document, Node *node);
Node *readXml(Document *document, const char *text, size_t length);     // the same for XML, where names keep their capitals; NULL: it is not well formed
Node *readPart(Document *document, const char *html, size_t length, int isSvg);     // isSvg: for inside a drawing; an element "#document-fragment" with what is in it
Node *copyNode(Document *document, const Node *node, int isDeep);
void writeHtml(const Node *node, int isInside, Buffer *text);
int isEmptyNode(const Node *node);  // a text that is only spaces
int isInDocument(const Document *document, const Node *node);
void renewSheets(Document *document);

// Puts the sheets that `sheet` wants before itself (@import) in front of it.
void findImports(Document *document, SheetSource *sheet);

// The picture `reference` leads to from `base`, or from the document's address if that is NULL.
// NULL: the document may not have it. Whoever has the document fetches the ones that are wanted.
Image *imageAt(Document *document, const char *base, const char *reference);
Image *imageOf(Document *document, Node *node);              // that an <img> shows; it is chosen once
void freeImages(Document *document);

// Drawings (Drawing.c).
int looksLikeDrawing(const char *bytes, size_t length);
int openDrawing(Document *host, Image *image, const char *bytes, size_t length);    // 0: it is none
void measureDrawing(Image *image);                          // its own size, after its attributes have changed
void forgetDrawings(Document *document, int hasNewPicture); // they are drawn again; hasNewPicture: also those that are files, as they may show it
void sizeOfImage(const Image *image, double density, double *width, double *height);
// In so many pixels, which are so many points; the colors weakened by alpha, to be freed. NULL: there is no memory for it.
uint64_t drawingSum(const Drawing *drawing);                // the same for two that look the same; 0: that is not known
uint32_t *drawnPixels(const Drawing *drawing, int width, int height, double across, double down);

// Drawing by scripts (Drawing.c; CanvasScript.c is what they call). A path is numbers: 0 and a place to begin
// there, 1 a line to a place, 2 a curve with two places that bend it and its end, 3 back to where it began.
typedef struct {
    enum { CanvasColor, CanvasLine, CanvasRound, CanvasPicture } kind;
    uint32_t color;
    double numbers[6];              // of a line from and to where; of a round one two circles; of a picture which part of it: left, top, right, bottom
    struct { double place; uint32_t color; } stops[STOPS_ON_CANVAS];
    int stopCount;
    const Bitmap *picture;
    unsigned repeat;                // 1: across, 2: down; 4: it has no room around it, its edges go on
    int isPicked;                   // its pixels are seen as squares
    double matrix[6];               // from where it is said to pixels
} CanvasPaint;
typedef struct { double width, miter, dashOffset; int end, join, dashCount; double dashes[32]; } CanvasPen;     // end, join: LineEnd and LineJoin
typedef struct { const double *path; int count, isEvenOdd; const char *text; const struct FontChoice *font; double x, y, stretch; double matrix[6]; const CanvasPen *pen; } CanvasShape;    // a path, or a text; pen NULL: it is filled
void drawOnCanvas(const Bitmap *bitmap, const CanvasShape *shape, const CanvasPaint *paint, double alpha, const char *how, const uint8_t *clip);
uint8_t *clipOnCanvas(const Bitmap *bitmap, const CanvasShape *shape, const uint8_t *clip);     // to be freed
int openCanvas(Image *image);                               // makes its pixels; 0: there is no memory for them
void sizeCanvas(Document *document, Node *node);            // empties it, too
void fetchCanvas(Image *image);                              // what was drawn on it in space gets into its bitmap
const uint32_t *canvasPixels(Image *image, int width, int height);     // of one that is drawn on in space, in that size, until it is drawn on again; NULL: its bitmap has them
void touchCanvas(Document *document, Image *image);         // something was drawn on it
void emptyBoard(Image *image);                              // it has another size
void freeBoard(Image *image);
void showGls(Document *document);                           // what was drawn in space gets into the pictures
void beginCanvases(Document *document);     // and the GPU can begin with them

// MARK: Forms (Forms.c)

enum ControlKind { ControlText, ControlSecret, ControlArea, ControlCheck, ControlRadio, ControlChoice, ControlFile,     // fields, which draw themselves
                   ControlOption, ControlSend, ControlReset, ControlPush, ControlPicture, ControlHidden };
typedef struct Control {
    enum ControlKind kind;
    Node *node, *form;              // form: the element, or NULL
    struct Control *owner;          // the choice an option belongs to
    const char *label;              // of an option; of others what they start with
    Buffer value;                   // what is typed in it, or sent for it
    int isOn;                       // checked, or chosen
    int isMultiple, rows;           // of a choice: whether several can be chosen; how many are shown at once, 0: only the chosen one
    int caret, anchor;              // places in the value; what is between them is selected
    double scrolledAcross, scrolledDown;
    Buffer before;                  // what undoing brings back
    int isTyping, canUndo;
    struct Control *next, *nextListed;  // nextListed: only while the list is made again
    int isListed;
} Control;

void addControl(Document *document, Node *node, Node *form);    // if the element is one
void finishControls(Document *document);
Control *finishNewControls(Document *document, const Node *current);   // while a page comes. The option that `current` is in, whose text may go on: without its label it is done again
void renewControls(Document *document);                         // their list, after elements came and went
Control *controlOf(Document *document, Node *node);             // also of an element that is not in the page; NULL: it is none
void setControlValue(Control *control, const char *text);
void freeControls(Document *document);
int isField(const Node *node);
int isDisabled(const Node *node);
int isTyped(const Control *control);                            // text is typed in it
Control *optionAfter(const Control *choice, const Control *option);     // NULL: the first; and after the last
const char *chosenLabel(const Control *choice);
void chooseOption(Control *option);                                   // or takes the choice back, where there can be several
Control *check(Document *document, Control *control);           // a click on a box or a round one; the round one that goes off for it, or NULL
void resetForm(Document *document, const Node *form);
Control *controlOfLabel(Document *document, Node *label);

// Changes the text; what is selected is replaced.
void typeText(Control *control, const char *text, size_t length);
void eraseText(Control *control, int isForward, int isWord);
void undoTyping(Control *control);
int placeBeside(const Control *control, int place, int isForward, int isWord);

// What a form sends. 0: it leads nowhere. `x` and `y` are for a picture that was clicked.
typedef struct { char address[2300]; int isPost; char kind[96]; Buffer body; } Submission;
int submitForm(Document *document, Node *form, const Control *button, int x, int y, const char *pageAddress, Submission *submission);
Control *missingAnswer(Document *document, const Node *form);   // the first that has to be filled in and is not
Control *usualButton(Document *document, const Node *form, int *isAlone);    // that Return presses; isAlone: there is but one line of text

// MARK: Cookies (Cookies.c)

typedef struct Cookie {
    char *domain, *path, *name, *value;
    int isHostOnly, isSecure, isHttpOnly, isStrict, isForAll;     // isForAll: other sites may have it sent too
    uint32_t created, expires;      // seconds since 1970
    struct Cookie *next;
} Cookie;
typedef struct { Cookie *first; } Jar;
enum Reach { ReachSame, ReachFollowed, ReachSent, ReachScript };    // who wants the page: the same site or nobody, a link of another, or a form of another; or a script of the page itself wants to read them

int isSameSite(const char *address, const char *other);
void takeCookie(Jar *jar, const char *address, const char *line, uint32_t now);     // a Set-Cookie header
void addCookies(const Jar *jar, const char *address, enum Reach reach, uint32_t now, Buffer *header);   // "a=b; c=d", or nothing
void readJar(Jar *jar, const char *text, uint32_t now);
void writeJar(const Jar *jar, Buffer *text);
void freeJar(Jar *jar);

// MARK: Styles (Css.c)

// So many pixels and so much of the room there is, together.
typedef struct { double pixels, percent; int isAuto; } Length;     // isAuto: 1, or as wide as what is in it
#define AUTO_MOST 2                 // would like to be
#define AUTO_LEAST 3                // must be
#define AUTO_FIT 4                  // would like to be, if there is room
typedef struct FontChoice { double size; int weight, isItalic, family; unsigned scale; } FontChoice;     // family: of familyNumber
#define FONT_EXACT 1                // scale: its size was said in pixels
#define FONT_SMALL 2                // it is smaller as it is the usual one for programs
#define FONT_TABULAR 4              // all digits are as wide as each other
#define FAMILY_SYSTEM 1
#define FAMILY_FIXED 2
enum LineKind { LineSolid, LineDashed, LineDotted, LineDouble, LineGroove, LineRidge, LineInset, LineOutset, LineWavy };
typedef struct { double width; uint32_t color; int isShown, hasColor; enum LineKind line; } Edge;   // without a color it is the text's

// How an element stands among the others, and what is in it among itself.
enum Display { DisplayInline, DisplayBlock, DisplayInlineBlock, DisplayListItem, DisplayContents, DisplayNone,
               DisplayRowGroup, DisplayRow, DisplayCell, DisplayCaption, DisplayColumn };
enum Inside { InsideFlow, InsideFlex, InsideGrid, InsideTable };
enum Place { PlaceNormal, PlaceStart, PlaceCenter, PlaceEnd, PlaceStretch, PlaceBetween, PlaceAround, PlaceEvenly };
enum FloatSide { FloatNone, FloatLeft, FloatRight };
#define CLEAR_LEFT 1
#define CLEAR_RIGHT 2
#define OVERFLOW_HIDDEN 1
#define OVERFLOW_SCROLLED 2         // by the user, where its height is limited
enum Side { SideTop, SideRight, SideBottom, SideLeft };
enum TextAlign { AlignLeft, AlignCenter, AlignRight, AlignStart };
enum WhiteSpace { SpaceNormal, SpaceNoWrap, SpacePre, SpacePreWrap, SpacePreLine };
enum TextCase { CaseAsIs, CaseUpper, CaseLower, CaseCapitals };
enum ListStyle { ListDisc, ListCircle, ListSquare, ListDecimal, ListLowerLetters, ListUpperLetters, ListLowerRoman, ListUpperRoman, ListNone };
enum VerticalAlign { VerticalBaseline, VerticalSub, VerticalSuper, VerticalTop, VerticalMiddle, VerticalBottom };
enum Position { PositionStatic, PositionRelative, PositionAbsolute, PositionFixed, PositionSticky };
#define DECORATION_UNDER 1
#define DECORATION_THROUGH 2
#define DECORATION_OVER 4

// A column or row of a grid.
typedef struct { Length least, most; double fraction; enum { RepeatOnce, RepeatFill, RepeatFit } repeat; } Track;
typedef struct { Track *tracks; int count; } Tracks;
typedef struct { int start, end, span; } Lines;     // from 1, or from the end if negative; 0: not said

// Colors that go over into each other, along a line or outwards from a point.
#define STOP_LIMIT 32
enum GradientKind { GradientLine, GradientRound, GradientTurning };
enum GradientExtent { ExtentFarthestCorner, ExtentClosestSide, ExtentFarthestSide, ExtentClosestCorner };
typedef struct {
    enum GradientKind kind;
    int isRepeated, count, isCircle, hasReach;
    enum GradientExtent extent;     // of a round one, unless it says how large it is
    Length reach[2];
    double angle;                   // in degrees, 0 is upwards and 90 to the right; negative: to the corner -1 right above, -2 right below, -3 left below, -4 left above
    Length center[2];
    struct { uint32_t color; Length place; } stops[STOP_LIMIT];     // auto: evenly between the others
} Gradient;

// The pictures behind an element's contents, or those its contents are seen through.
enum BoxKind { BoxBorder, BoxPadding, BoxContent, BoxText };
typedef struct {
    const Gradient *gradient;       // or NULL
    const char *picture, *base;     // a picture's address, and what that begins from
    struct Image *image;            // it, once laid out
    Length place[2], size[2];       // percent: of the room that is left
    enum { FitOwnSize, FitCover, FitContain } fit;
    unsigned repeat;                // 1: across, 2: down
    enum BoxKind clip, origin;      // where it is seen, and what its place is in
    enum { JoinsAll, JoinsWithout, JoinsInside, JoinsApart } joins;     // of a mask: how it goes together with those below
} Backdrop;
// How lines under, over and through text look. thickness, offset: negative or auto is the usual.
typedef struct { uint32_t color; int hasColor; enum LineKind line; int hasThickness, hasOffset; double thickness, offset; } Ruling;
typedef struct { Backdrop *list; int count; } Backdrops;        // the uppermost is first

// How something gets from one look to another. duration, delay: in milliseconds.
typedef struct { double x1, y1, x2, y2; int steps, jumpsFirst; } Ease;     // steps: 0 for a curve
#define FILL_AFTER 1
#define FILL_BEFORE 2
typedef struct { const char *name; unsigned groups; double duration, delay, times; Ease ease; int direction, fill, isPaused; } Motion;    // name: of an animation; groups: what a transition is about; direction: 0 as it is, 1 back, 2 and 3 there and back
typedef struct { Motion *list; int count; } Motions;
// What can be on its way.
enum LookGroup { GroupOpacity = 1, GroupTurn = 2, GroupColor = 4, GroupBackground = 8, GroupPictures = 16, GroupEdges = 32, GroupShadows = 64, GroupTextShadows = 128, GroupFilters = 256, GroupOutline = 512, GroupCorners = 1024, GroupSight = 2048, GroupEnd = 4096 };
typedef struct { double place; unsigned groups; const struct Style *style; Ease ease; int hasEase; } MotionFrame;
typedef struct Moving Moving;
typedef struct Shadow { double x, y, softness, spread; uint32_t color; int hasColor, isInside; struct Shadow *next; } Shadow;
enum FilterKind { FilterBlur, FilterBrightness, FilterContrast, FilterGray, FilterInvert, FilterSaturate, FilterSepia, FilterTurn, FilterOpacity, FilterShadow };
typedef struct Filter { enum FilterKind kind; double amount, x, y; uint32_t color; struct Filter *next; } Filter;
#define CLIP_POINT_LIMIT 64
// transform, one step after another. numbers: of a scale three, of a turn its axis and the degrees, of a
// skew two in degrees, of a matrix all, column by column; of a move only how far it goes to the front.
typedef struct { enum StepKind { StepMove, StepScale, StepRotate, StepSkew, StepMatrix, StepPerspective } kind; Length move[2]; double numbers[16]; } TurnStep;
typedef struct { int count; TurnStep steps[]; } TurnSteps;
// From one plane to another: three rows. The last one says how much smaller things get further away.
typedef struct { double v[9]; } Flat;
typedef struct {
    enum { ClipPolygon, ClipInset, ClipRound } kind;
    enum BoxKind box;
    int count, isEvenOdd, isCircle, reachKind[2];   // reachKind: 0 its size, 1 to the closest side, 2 to the farthest
    Length inset[4], radius[4], center[2], reach[2];
    Length points[][2];
} ClipShape;
enum ObjectFit { FitFill, FitInside, FitAround, FitAsIs, FitSmaller };

// How shapes of a drawing are painted. What is in an element gets all of it from it.
typedef struct {
    enum { PaintNone, PaintColor, PaintText, PaintServer } kind;    // PaintText: the color of text; PaintServer: a gradient or pattern
    uint32_t color;                 // of a server that is not there: instead
    const char *server;             // its id
} Paint;
enum LineEnd { EndFlat, EndRound, EndSquare };
enum LineJoin { JoinMiter, JoinRound, JoinBevel };
typedef struct {
    Paint fill, stroke;
    double fillOpacity, strokeOpacity, width, miter, dashOffset;
    const double *dashes;
    int dashCount, isEvenOdd, clipsEvenOdd;
    enum LineEnd end;
    enum LineJoin join;
    enum TextAlign anchor;          // of a text: which of its places is where it is put
} Ink;

// The variables an element sets, found by their names; `outer`: those of the elements around it.
typedef struct CustomProperty { const char *name, *value; } CustomProperty;
typedef struct Customs { struct Customs *outer; CustomProperty *slots; unsigned mask; } Customs;

typedef struct Style {
    // What is in an element gets these from it.
    uint32_t color;                 // 0xAARRGGBB
    FontChoice font;
    Length lineHeight;              // percent of the font's size, or pixels; auto: the usual
    double letterSpacing;
    Length textIndent;
    enum TextAlign textAlign;
    enum WhiteSpace whiteSpace;
    enum TextCase textCase;
    enum ListStyle listStyle;
    int isHidden;
    unsigned decoration;
    Ruling ruling;
    double wordSpacing;
    int isRightToLeft;
    uint32_t fillColor;             // of letters, instead of `color`
    int hasFillColor;
    int breaksWords;                // 1: where one is too long for a line, 2: and they need no more room than a letter, 3: anywhere
    int isBalanced;                 // its lines are about as long as each other
    Customs *customs;
    int alignsBlocks;               // textAlign is for blocks too, as in <center>
    int collapsesBorders;           // of a table's cells
    double spacing[2];              // between them, across and down
    const Ink *ink;                 // NULL: black, without lines
    double zoom;                    // of all around it and its own together; lengths have it in them already
    // These are its own.
    enum Display display;
    int hasOwnLines;                // under its text
    int takesOwn;                   // it has some of these from the element around it (inherit)
    enum Position position;
    enum VerticalAlign verticalAlign;
    uint32_t background;
    Backdrops backdrop, mask;       // in a drawing the picture of a mask is #id
    const Shadow *shadows, *textShadows;
    const ClipShape *clipShape;     // or NULL
    const Filter *filters[2];       // of it, and of what is behind it
    Edge outline;
    double outlineOffset;
    const char *cut;                // clip-path: #id, or NULL
    const char *filter;             // #id, or NULL
    const char *turn;               // transform, as it was written, or NULL
    Motions transitions, animations;
    uint32_t stopColor;             // of a <stop>
    double stopOpacity;
    enum ObjectFit objectFit;       // of a picture in the room it has
    Length objectPlace[2];
    double ratio;                   // of width to height; 0: none
    Length margin[4], padding[4], offsets[4];
    Edge borders[4];
    Length radius[4], radiusDown[4];    // left above, right above, right below, left below; across and down
    Length width, height, leastWidth, mostWidth, leastHeight, mostHeight;   // auto: no limit
    int isBorderBox, overflow, cutsAcross;      // cutsAcross: overflow-x
    double opacity;
    int hasOwnLook;                 // appearance: none; no marks are drawn in it
    enum Inside inside;
    enum FloatSide floating;
    unsigned clear;
    int hasLevel, level;            // z-index
    int hasFixedTable;              // table-layout: fixed; only the first row says how wide columns are
    int isContainer;                // sizes in it can go by its own: container-type
    const char *containerName;      // or NULL
    int isIsolated;                 // the levels of what is in it are only for there
    int isPassed;                   // pointer-events: none; clicks go to what is behind it
    const TurnSteps *moves;         // transform, with translate, rotate and scale before it; or NULL
    const TurnSteps *ownMoves[4];   // what that is made of: translate, rotate, scale and transform, each of which moves by itself
    int isTurned;                   // they do more than to move it
    int isKept;                     // only where it is and how much is seen through it is on its way: it is drawn once (Kept.c)
    int hasOtherShadow;             // and its shadow, which is then drawn for every picture
    Length shift[2];                // where they only move it: how far, in percent of its own size
    Length origin[2], eye[2];       // transform-origin and perspective-origin
    double perspective;             // for what is in it; 0: none
    const char *content;            // of what is generated, as in the sheet
    Length gap[2];                  // between columns, and between rows
    int isColumn, isReversed, wraps, order;     // a flexible box; its items have the rest
    double grow, shrink;
    Length basis;
    enum Place justifyContent, alignContent, justifyItems, alignItems, justifySelf, alignSelf;
    Tracks columns, rows;
    const char *areas, *area;       // names of the parts of a grid, and which one this is in
    Lines columnLines, rowLines;
} Style;

// Gives every element its style, for a window of this size.
// Turn.c:
void settleMoves(Style *style);     // from its `moves`: whether it is turned, or how far it is only moved
Flat joinedFlat(const Flat *outer, const Flat *inner);
int turnedBack(const Flat *flat, Flat *back);
int placeOnFlat(const Flat *flat, double *x, double *y);
void boundsOnFlat(const Flat *flat, double *left, double *top, double *right, double *bottom);
Flat flatFor(const Style *style, double x, double y, double width, double height, const Style *outer, const double around[4]);
const TurnSteps *mixedSteps(const TurnSteps *from, const TurnSteps *to, double share, Pool *pool);
const TurnSteps *joinedSteps(const TurnSteps *const parts[4], Pool *pool);       // one after the other

void styleDocument(Document *document, double width, double height);
void restyleFrom(Document *document, Node *changed, double width, double height);   // after something about this one has changed
int updateStyles(Document *document, double width, double height);    // after changes by scripts; whether it has to be laid out again
int updateLooks(Document *document, double width, double height);
void noteState(Document *document, const char *state, const Node *old, const Node *now);     // ":hover" and the like: from what to what
int isOnlyLooks(const Style *old, const Style *now);
int readFrames(Document *document, Node *node, const char *name, const Style *style, MotionFrame *frames, int limit, Pool *pool);
void forgetStyles(Document *document);

// Moving.c:
typedef struct { double left, top, right, bottom; } Patch;      // of the window, in points
#define PATCH_LIMIT 48
typedef struct { Patch list[PATCH_LIMIT]; int count; } Patches;
void beginTransitions(Document *document, Node *node, const Style *old, const Style *now);
void holdMotions(Document *document);
int hasTransitions(const Document *document);       // under way, so it is over soon
void goOnWithMotions(Document *document);
void loseMotionStyles(Document *document);
void freeMotions(Document *document);
void forgetLooks(Document *document);
void doubtMoving(Document *document);           // their styles are made anew in the same place, so nothing is kept of them for the next layout
void styleDrawing(Document *document);          // a document of its own, while another one's sheets stay as they are
// For elements that are seen in another place than their own (<use>): the style one has with `around` for the element around it.
extern unsigned stylesMade;         // how often all styles were made anew
extern unsigned sheetReadings;      // how often sheets were read: the same rules as long as it stays
int borrowSheets(Document *document);           // 1: another one's were in use and have to be given back
void returnSheets(void);
Style *styleUnder(Node *node, const Style *around, Pool *pool);
double pixelsOf(Length length, double whole);   // auto is 0
typedef struct Query Query;                     // a list of selectors
Query *readQuery(Document *document, const char *text);     // NULL: it is not one
int answersQuery(const Node *node, const Query *query, const Node *scope);
void freeQuery(Query *query);
int describeStyle(const Node *node, const char *property, Buffer *text);    // 0: not known
int knowsProperty(const char *property);
int readColor(const char *text, uint32_t *color);
// For pictures: whether a media query holds, and how wide one is by its `sizes`, in the document that was styled last.
int mediaQueryHolds(const char *query);
double widthFromSizes(const char *sizes);

// MARK: Letters (Glyphs.c)

// Everything is measured in points; a picture has `scale` pixels to one each way.
typedef struct Letter { const struct Face *face; unsigned glyph, character; double advance, shift; int isJoined; } Letter;    // face NULL: there is nothing to see
// The next one of a text that begins at `start`: often a character, but it can be several that are one picture.
void nextLetter(const FontChoice *font, const char *start, const char **text, const char *end, Letter *letter);
void placeLetters(const FontChoice *font, double spacing, const char *text, int length, void (*take)(void *context, const Letter *letter, double x), void *context);
double advanceOf(const FontChoice *font, unsigned character);
double widthOfText(const FontChoice *font, double letterSpacing, const char *text, int length);
double ascentOf(const FontChoice *font);
double descentOf(const FontChoice *font);
double usualLineHeight(const FontChoice *font);
void reachOfText(const FontChoice *font, const char *text, int length, double *above, double *below);
int inkOfText(const FontChoice *font, const char *text, double box[4]);     // left, top, right and bottom of what is drawn, from where it begins on its line; 0: nothing is
int askForFont(const FontChoice *font, const char *text);      // the page's own fonts these letters are in: 0 there are none, 1 they are to come, 2 they are here
int isFixedFont(const FontChoice *font);
int isRightToLeft(unsigned character);
int isWordRightToLeft(const char *text, int length);
int familyNumber(const char *names);            // of a list as in font-family
const char *familyNamed(int number);
void useFonts(Document *document);              // whose own fonts count from now on; NULL: nobody's
unsigned fontsInUse(void);                      // another number when letters can be others than before
int beginFonts(Document *document);             // those that are wanted get a source to be fetched; how many
int takeFonts(Document *document);              // reads those whose source is here; whether there are others now
void freeFonts(Document *document);
void useFontFolder(const char *folder);
typedef struct Glyph {
    int isMade, face, size;
    unsigned glyph;
    uint32_t look;
    int left, top, width, height;       // in pixels, from the place on the baseline where it is written
    uint8_t *coverage;
    uint32_t *colors;                   // instead, of a picture; premultiplied
} Glyph;
// The lines a letter is made of, in points from its place on the baseline; how many. `pen`: how thick they are.
typedef struct { float fromX, fromY, toX, toY; } LetterLine;
typedef struct { LetterLine *list; int count; } LetterLines;
int linesOfLetter(const FontChoice *font, const Letter *letter, LetterLines *lines, double *pen);    // pen 0: they go around it. To be freed.
const Glyph *glyphFor(const FontChoice *font, const Letter *letter, int scale, int part, uint32_t color);   // until the next is asked for; `part` quarters of a pixel further right

// MARK: Layout (Layout.c)

enum ItemKind {
    ItemBox,            // a background and borders
    ItemInline,         // the same, of a part of a line
    ItemImage,
    ItemScroller,       // the mark that shows how far something in the page is scrolled
    ItemField,          // something to type or choose in, with its text
    ItemText,
    ItemAtom,           // stands for the next `span` items while a line is made; nothing to draw
    ItemAside,          // likewise, but they are not in the line: a float, or something with a place of its own
    ItemClip            // the part of the page an element with overflow: hidden may show things in
};
typedef struct Clip { double left, top, right, bottom; } Clip;
// What stays in sight when the page scrolls on (position: sticky): from where it is so far below the
// window's upper end, for as long as there is room in what it is in.
typedef struct Stick { double top, y, room; } Stick;
// Something is laid out as if it were straight, and seen as if it were not.
typedef struct Turned {
    Flat forth, back;               // from where it is laid out on the page to where it is seen, or to where it is in the next one it is in
    int isSeen;                     // it has a side to be seen from
    int isMoving;                   // it is drawn fast
    const struct Turned *outer;     // that it is in, or NULL
    const Clip *clip;               // what cuts it off, or NULL
} Turned;
typedef struct Item {
    enum ItemKind kind;
    double x, y, width, height;     // of a text y is its baseline
    Node *node;
    const Style *style;
    const char *text;
    int length, span;
    double lead;                    // the space before a text, for lines under it
    int isCutLeft, isCutRight;      // it goes on in the line before, or after
    int isPending;                  // an aside that waits for the block it is placed in
    int isFixed;                    // it is placed in the window and does not scroll
    const struct Stick *stick;      // or it stops scrolling for a while; NULL: it does not
    int isMarker, number;           // of a text: which one it is; -1: it is not to be copied
    const Clip *clip;               // or NULL
    const Turned *turned;           // that it is in, or NULL
    int laid;                       // which one it was before they were put in order
} Item;                             // in the order they are drawn
// Items that are drawn as if they were one picture, of which less is seen, or something else is made.
typedef struct Veil { int first, end; double opacity; Node *node, *owner; } Veil;    // node: whose mask or filters they have, or NULL; owner: whose they are
typedef struct Page {
    Item *items;
    int count;
    Veil *veils;                    // by where they begin; one is in another or beside it
    int veilCount, isOrdered;
    double width, height;
    Document *document;
    uint32_t background;
    Node *backdrop;                 // whose picture is behind all of it, or NULL
    const Node *focus;              // what keys go to, or NULL
    int hasRing;                    // that is marked by a ring
    struct TextPlace { int number, byte; } selection[2];    // from one text to another, either way round
    int isSelected;
} Page;
typedef struct TextPlace TextPlace;

void layOutDocument(Document *document, double width, double height, Page *page);    // of the window
// How far the page is scrolled for this item, whose y is that on the page.
static inline double scrollFor(const Item *item, double scroll) {
    if (item->isFixed) return 0;
    if (!item->stick) return scroll;
    double shift = scroll + item->stick->top - item->stick->y;
    return scroll - (shift < 0 ? 0 : shift > item->stick->room ? item->stick->room : shift);
}
void orderItems(Document *document, Page *page);
void findBackdrops(Document *document, Node *node);
int seenPlace(const Item *item, double scroll, double edges[4]);     // Paint.c
int seenKept(const Node *node, const Item *first, double scroll, double edges[4]);     // the same for something whose picture is kept, as exactly as that says; 0: there is none
void showLooks(Document *document, Page *page, double scroll, double height, Patches *patches);      // after updateLooks said 1: where it has to be drawn again
// Everything as it is at that time, in milliseconds. When it is to be called again: 0 for the next picture, -1 for not at all.
void showCanvases(Document *document, const Page *page, double scroll, double height, Patches *patches);     // those that were drawn on
int moveThings(Document *document, Page *page, double now, double scroll, double height, Patches *patches, void (*ended)(Node *node, int isAnimation));
void renewTurns(Document *document, Page *page);
int placeInTurned(const Turned *turned, double *x, double *y);
void placeTurned(Node *node, const Item *box, const Item *around);   // after something about how it is turned is another
void freePage(Page *page);
Node *nodeAt(const Page *page, double x, double y, double scroll);  // what is drawn there last, or NULL; y is that on the page

// Text on the page that is selected (Select.c).
TextPlace textPlaceAt(const Page *page, double x, double y, double scroll);     // number -1: there is no text
void selectAround(Page *page, TextPlace place, int isBlock);    // the word, or all of its block
void selectAll(Page *page);
void selectedText(const Page *page, Buffer *text);
const Node *blockAround(const Node *node);

// Lines in a field (Forms.c), in points from its upper left corner.
typedef struct { int start, end, next; } FieldLine;             // next: where the one after it begins, -1: it is the last
unsigned shownCharacter(const Control *control, const char **text);     // a dot for each secret one
void fieldLineAt(const Item *item, int from, FieldLine *line);
double fieldLineHeight(const Style *style);
double fieldTop(const Item *item);                              // of the first line
double fieldStart(const Item *item, double width);              // of a line that wide
double widthInField(const Item *item, int from, int to);
int fieldPlaceAt(const Item *item, double x, double y);
void showCaret(const Item *item);
void moveCaretDown(const Item *item, int lines, int selects);
void sizeOfField(const Node *node, double *width, double *height);

// The options of a choice, in a list above the page.
typedef struct { Control *option; const char *text; } ChoiceRow;        // without an option it is a heading
typedef struct { Control *choice; ChoiceRow *rows; int count, first, visible, under; double x, y, width, height; } ChoiceList;  // rows is NULL: it is closed
#define CHOICE_ROW 22
void openChoices(ChoiceList *list, Control *choice, double x, double y, double fieldWidth, double fieldHeight, double width, double height);
void closeChoices(ChoiceList *list);
int choiceAt(const ChoiceList *list, double x, double y);          // -1: none
void moveChoice(ChoiceList *list, int rows);

// MARK: Drawing (Paint.c)

typedef struct { void *pixels; uint32_t bytesPerRow; int width, height, scale; } Picture;   // size in pixels
// The same when only the scrolling is another since the picture was drawn, with a scroller on it. What is still right is moved.
void paintScrolled(const Page *page, double before, double scroll, const Picture *picture);
Patch paintPatches(const Page *page, double scroll, const Picture *picture, const Patches *patches);     // what all it has drawn is in, in pixels
extern int canvasFills;                // the last canvas a GPU has shown is all of the picture, with what is above it
void letCanvasBeLate(int may);         // a GPU may still be at it after these; then nothing may be drawn there before finishLateCanvas
int isCanvasLate(void);
// Over.c: what is above a canvas that is all of the window.
void forgetOver(void);
void forgetOverAt(const Node *node, double left, double top, double right, double bottom);      // points in the window; node: whose place it is, or NULL
int noteOverCanvas(const Node *node);       // it was drawn on: whether that is all to be known
void compareOver(const Page *page);         // after a layout: what of it is another now
void awaitLateCanvas(void);             // until the GPU is done with it
void finishLateCanvas(const Page *page, double scroll, const Picture *picture);
int paintAroundCanvas(const Page *page, double scroll, const Picture *picture);     // all of it, where a GPU shows a canvas; 0: it is to be painted like any other
// Rows of the page that are drawn before they are in sight, for paintScrolled.
int paintAhead(const Page *page, double before, double scroll, const Picture *like);       // one part more, for a picture of that size, first where it was scrolled to; 0: there is no more to do
void forgetAhead(void);                                                     // after anything about the page has changed,
void forgetBehind(void);                                                    // what is drawn of all that is below them,
void doubtBehind(void);
void forgetBehindAt(const Node *node, int first, double left, double top, double right, double bottom);        // or only there, in points of the window, as this one is another now; first: its first item, as what is above does not matter
void forgetKept(void);                                                      // what is drawn of things on their way,
void forgetKeptAround(const Node *node, int isItself);                      // or only of what this one is in, and of itself
void forgetAheadAt(double left, double top, double right, double bottom);   // or only there, in points of the page
void paintPage(const Page *page, double scroll, const Picture *picture);    // the part that begins `scroll` points down
// The mark at the right that shows how far down the picture is; nothing when all of the page is in it.
#define SCROLLER_WIDTH 12
typedef struct { double top, height; } Scroller;    // in points of the picture; height 0: there is none
Scroller scrollerOf(const Page *page, double scroll, double height);
void paintScroller(Scroller scroller, const Picture *picture);
void paintChoices(const ChoiceList *list, const Picture *picture);

// MARK: Scripts (Script.c, and Page.js, which is JavaScript itself)

// Something a script is made of that comes from elsewhere. Whoever has the page fetches those that are wanted.

typedef struct {
    int number;                         // to answer it by
    const char *method, *address, *headers, *body;      // headers: lines ended by \r\n; body: NULL if there is none
    size_t bodyLength;
    int isOpen, isSimple, sendsCookies; // isOpen: its answer is not for the script to see; isSimple: another site's server need not be asked first; sendsCookies: to another site too
    int isStreaming;                    // headers first, then one body portion for each pullFetching call
} ScriptRequest;

// Video jobs belong to one document and are addressed by its node. Every call is nonblocking:
// Open copies the supplied bytes before returning; workers own decoding and GPU waits. Poll
// publishes frames on the browser thread before returning ready >= 2. Close cancels a job and
// detaches it from the node; worker cleanup must not retain the node or document afterwards.
// A missing callback means unsupported. No codec capability is implied by this interface.
// OpenStream starts empty. Append copies only state.consumed bytes (zero means retry later);
// the caller retains the suffix. Finish marks EOF after accepted input; Poll reports validation
// failures asynchronously. These operations do not wait for parsing, decoding or presentation.
enum ScriptVideoOperation { ScriptVideoOpen = 1, ScriptVideoPoll, ScriptVideoPlay, ScriptVideoPause, ScriptVideoClose,
    ScriptVideoOpenStream, ScriptVideoAppend, ScriptVideoFinish };
typedef struct {
    double position, duration;
    double gain;                    // input: effective media volume 0..1; NAN leaves it unchanged
    uint32_t width, height;
    int ready, paused, ended, error; // ready: 0..4, error: media error code 1..4 or zero
    size_t consumed;                // Append only: exact copied prefix, never more than length
    size_t inputPending;            // streaming mailbox bytes not yet consumed by the parser
} ScriptVideoState;

typedef struct Scripts Scripts;

// What scripts can have done outside of their document.
typedef struct {
    const struct JSRuntimeOptions *machine;             // NULL: as it is on this computer
    size_t memory;                                      // the most they may take; 0: whatever there is
    size_t tidiesFrom;                                  // when they have so much, what nothing leads to any more is looked for; 0: a quarter of that
    uint32_t patience;                                  // milliseconds one may calculate for
    uint32_t (*milliseconds)(void);
    int (*isUnwanted)(void);                            // asked while one runs: whether it should end
    const Page *(*layOut)(void);                        // the page as it is now
    void (*view)(double *width, double *height, double *scroll, int *scale);
    void (*scroll)(double place);
    void (*leadTo)(const char *address, int isInstead);
    void (*move)(int steps);                            // in what was visited; 0: once more
    void (*visit)(const char *address, int isInstead);  // it is said to be another page now
    int (*visitCount)(void);
    void (*fetch)(const ScriptRequest *request);
    void (*stopFetching)(int number);
    char *(*fetchNow)(const char *address, size_t *length, int isOpen);     // to be freed; NULL: it did not come. isOpen: another site need not allow it
    void (*cookies)(Buffer *text);
    void (*takeCookie)(const char *line);
    void (*readStore)(Buffer *text);                    // what this site keeps on this computer
    void (*writeStore)(const char *text, size_t length);
    void (*say)(const char *text);
    int (*ask)(const char *text);                       // waits for the answer
    void (*focus)(Node *node);                          // NULL: nothing
    const Node *(*focused)(void);
    void (*send)(Node *form, Node *button);
    void (*note)(const char *text);                     // for whoever writes the page
    void (*click)(Node *node);                          // as if somebody had
    int (*randomBytes)(void *bytes, size_t count);      // 0: it has them
    const char *referrer;                               // the page that led here, or NULL
    void (*playSound)(const void *samples, size_t byteCount);      // goes on where the last ones end; as /dev/sound wants them. NULL: there is none
    void (*keep)(uint64_t name, const void *bytes, size_t length);  // on this computer, for the next time,
    char *(*recall)(uint64_t name, size_t *length);     // and what was, to be freed, or NULL. Without these nothing is. `keep` is also called from another thread
    const uint8_t *keptKey;                             // KEPT_KEY_BYTES that only this user has, for compiled scripts (Compiled.c); NULL: none are kept
    ScriptFile *files;                                  // that were asked for while the page was coming, in the document's memory
    int (*video)(Document *document, Node *node, enum ScriptVideoOperation operation, const uint8_t *bytes, size_t length, ScriptVideoState *state); // 0: failed/unsupported
    void (*pullFetching)(int number);                    // grant one bounded response portion; NULL: whole-response delivery only
    int isSlow;                                         // this computer cannot draw in space in any useful time, so pages are told there is no WebGL
    // Address-aware hosts take precedence over the callbacks above; the address is the document's, never its <base>.
    void (*cookiesAt)(const char *address, Buffer *text);
    void (*takeCookieAt)(const char *address, const char *line);
    void (*readStoreAt)(const char *address, Buffer *text);
    void (*writeStoreAt)(const char *address, const char *text, size_t length);
    // Runtime-aware callbacks take precedence; request numbers are local to their owner.
    void (*fetchIn)(Scripts *owner, const char *from, const ScriptRequest *request);
    void (*stopFetchingIn)(Scripts *owner, int number);
    void (*pullFetchingIn)(Scripts *owner, int number);
    char *(*fetchNowFrom)(const char *from, const char *address, size_t *length, int isOpen);
    void (*endFetchingIn)(Scripts *owner);                // detach requests and file loads before the runtime is freed
    // Document-aware UI hosts take precedence, so child callbacks cannot act on the parent page.
    const Page *(*layOutIn)(Document *document);
    void (*viewIn)(Document *document, double *width, double *height, double *scroll, int *scale);
    void (*scrollIn)(Document *document, double place);
    void (*leadToIn)(Document *document, const char *address, int isInstead);
    void (*moveIn)(Document *document, int steps);
    void (*visitIn)(Document *document, const char *address, int isInstead);
    int (*visitCountIn)(Document *document);
    void (*focusIn)(Document *document, Node *node);
    const Node *(*focusedIn)(Document *document);
    void (*sendIn)(Document *document, Node *form, Node *button);
    void (*clickIn)(Document *document, Node *node);
} ScriptHost;

typedef struct { double x, y; int button, clicks, modifiers; const char *key, *code, *text; double down; Node *other; } ScriptEvent;

#define KEPT_KEY_BYTES 16
void keepCompiled(int isWaitedFor);                     // writes, on a thread, what was compiled since the last time
int hasScripts(Document *document);                     // whether there is anything to run
int earlyScript(const Document *document, const char *pageAddress, const Node *node, char *address, size_t capacity);      // whether this <script> or <link> will want a file, and which
Scripts *startScripts(Document *document, const char *address, const ScriptHost *host);     // NULL: there is no memory for them
// Independent runtime, explicitly supplied document-specific host (files must be NULL).
// End children before freeing their Documents; ending the parent also ends all descendants.
Scripts *startChildScripts(Scripts *parent, Document *document, const char *address, const ScriptHost *host);
// Binds an independent child runtime to a connected iframe in the parent's document.
// The host loads and owns the child Document; end its Scripts before removing the frame.
Scripts *startFrameScripts(Scripts *parent, Node *frame, Document *document, const char *address, const ScriptHost *host);
void endScripts(Scripts *scripts);
int runScripts(Scripts *scripts);                       // a part of what there is to do; milliseconds until there is more, or -1
int tellScripts(Scripts *scripts, Node *node, const char *kind, const ScriptEvent *event);      // node NULL: the document; 1: nothing else is to come of it
int tellWindow(Scripts *scripts, const char *kind);
ScriptFile *scriptFiles(Scripts *scripts);
void tellPicture(Scripts *scripts, const Image *image);  // it is here now, or never will be
void answerScripts(Scripts *scripts, int number, int status, const char *address, const char *headers, const char *body, size_t length);     // status below 0: it did not come
// Streaming answers use the same callback, with an additional phase. Headers and parts retain
// the request; End and Error release it. A part is at most 16384 bytes, supplied only on demand.
enum ScriptFetchPhase { ScriptFetchWhole, ScriptFetchHeaders, ScriptFetchPart, ScriptFetchEnd, ScriptFetchError };
void streamAnswerScripts(Scripts *scripts, int number, enum ScriptFetchPhase phase, int status, const char *address, const char *headers, const char *body, size_t length);
int areScriptsDone(const Scripts *scripts);             // those the page came with
int areOwnScriptsDone(const Scripts *scripts);          // those written in the page, but not the ones it does not wait for
void moveScripts(Scripts *scripts, const char *address, const char *kind);     // to another place on the page or in its history: hashchange or popstate
void lookAgain(Scripts *scripts);                       // the page was laid out or scrolled, for those that watch where things are
void runLink(Scripts *scripts, const char *text);       // what comes after javascript:

#endif
