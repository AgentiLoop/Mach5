// Getting things from the web and from files, which programs of their own do (Fetch.c): they are
// `webpage -f`, take one order after another, and keep their connections. What they answer comes
// in portions, each with its length in front; an empty one is the end.
#ifndef FETCH_H
#define FETCH_H

#include "X51.h"
#include "Web.h"

#define ADDRESS_LIMIT 2300
#define LARGEST_FILE (64u << 20)

// What a fetching program writes first; the contents follow.
typedef struct {
    int status, isPost;                 // isPost: a form has led there, and was not sent on from there
    int isDrawing;                      // a picture that comes as its text (SVG)
    uint32_t size, cookieBytes, headerBytes;    // size: of the contents, 0: not known; cookies come before them, lines of an address and what its server said, and then headers a script may see
    char address[ADDRESS_LIMIT], kind[128], problem[128];
} Answer;
// What a script asks for, for as long as it takes.
typedef struct Request { int number, isStarted; char *method, *address, *headers; Buffer body; int hasBody, isOpen, isSimple, sendsCookies, isStreaming, wantsPart; struct Request *next; Scripts *owner; char *from; } Request;
// What is wanted. `from` is the page it is for, or whose link or form leads there; "": nobody's.
typedef struct { const char *address, *from; int isGuess; SheetSource *sheet; Image *image; ScriptFile *file; Request *request; const Submission *form; } Wish;

int sendWish(int pipe, const Wish *wish, int isAgain);      // to a fetching program; 0: it is not there any more. isAgain: servers are asked whether what is kept is still right
void serveWishes(void) __attribute__((noreturn));      // that program: orders come from descriptor 0, answers go to 1
int originLength(const char *address);          // where an address belongs, like https://example.org:8000

// What is kept on the volume, in .desktop/Shelf: answers as long as their servers allow, and what took long to work out. The
// oldest goes when it gets too much.
void keepOnShelf(uint64_t name, const void *bytes, size_t length);
char *takeFromShelf(uint64_t name, size_t *length);        // to be freed; NULL: it is not there

// Cookies are those of all windows together, in a file only its owner can read.
extern Jar jar;
uint32_t universalTime(void);
void readCookies(void);
void takeCookies(char *lines);                  // each an address, a tab and what its server said

#endif
