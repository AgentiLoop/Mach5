// What the parts of the agent (Programs/agent.c, and the files here) share.
#ifndef X51_AGENT_H
#define X51_AGENT_H
#include <stddef.h>
#include "X51.h"
#include "X51Json.h"

#define LARGEST_FILE (4u << 20)

// agent.c
extern volatile int wasInterrupted;
void *mustHave(void *memory);               // ends the program if there is none
char *copyOf(const char *text);             // NULL: an empty one
int tend(void);                             // keys and the screen, while something goes on; whether that should stop
int fail(X51Text *output, const char *what, int error);
int missing(X51Text *output, const char *name);
int readWholeFile(const char *path, X51Text *text);                         // 0 or an error; only text
int readFileUpTo(const char *path, X51Text *text, uint32_t limit);          // the same for larger ones
int writeWholeFile(const char *path, const char *text, size_t length);      // 0 or an error
int makeFoldersFor(const char *path);                                       // 0 or an error
void makeAbsolute(const char *path, char full[X51_LONGEST_PATH]);           // from the working directory, or ~

// Search.c. Whether a tool failed; what it says either way is the output.
int globTool(const X51Json *input, X51Text *output);
int grepTool(const X51Json *input, X51Text *output);
// Patch.c
int patchTool(const X51Json *input, X51Text *output);
// Web.c
int fetchTool(const X51Json *input, X51Text *output);

// Undo.c: what files held before the tools changed them, for each prompt.
typedef struct { int index, files; const char *text; } UndoPrompt;          // index: into the conversation
void beginUndo(unsigned epoch, int index, const char *prompt);
void recordUndo(const char *path);          // before it is changed
int undoLast(X51Text *output);              // how many files; a line for each
int countUndoPrompts(unsigned epoch);
UndoPrompt undoPromptAt(unsigned epoch, int number);                        // from 0, the oldest
void rewindTo(unsigned epoch, int number, X51Text *output);
void clearUndo(void);
void addChanges(X51Text *output);           // what the files that were recorded are now, against what they were first

// Git.c: what git would say has changed in the repository of the working directory. 0: there is none.
int addRepositoryChanges(X51Text *output);

// The conversation (agent.c).
enum BlockKind { BlockText, BlockCall, BlockResult, BlockImage };
typedef struct Block {
    enum BlockKind kind;
    char *text;                 // of a call: its input, as JSON; of an image: what is in the file, in base64
    char *identifier, *name;    // of a call; a result has the identifier of its call, an image its kind as the name
    int isError;
    struct Block *next;
} Block;
typedef struct { int isAssistant; Block *blocks; } Message;
extern Message *history;
extern int messageCount;
extern unsigned historyEpoch;   // another one whenever something else is put in its place
Message *addMessage(int isAssistant);
Block *addBlock(Message *message, enum BlockKind kind, const char *text, const char *identifier, const char *name, int isError);
void forgetFrom(int first);
const char *agentPath(const char *name, char path[X51_LONGEST_PATH]);       // in ~/.agentiloop, or $AGENTILOOP_HOME

// Sessions.c: every conversation is kept in a file, in the form the other AgentiLoops have.
typedef struct { char identifier[48], folder[X51_LONGEST_PATH], provider[16], model[256]; uint32_t created, updated; } Session;
extern Session session;
void beginSession(void);
void saveSession(X51Text *problem);
int resumeSession(const char *which, X51Text *output);      // an identifier or a number of the list; whether it could
int continueSession(void);                                  // the last one of this folder; whether there is one
void listSessions(X51Text *output);
void addSessionTitle(X51Text *text);        // the first line of its first request, cut to 60 letters
void exportConversation(const char *path, X51Text *output); // NULL: a file named for the session
const char *replyFromEnd(int number, X51Text *text);        // 1 is the last one; NULL: there is none

// Notes.c: AGENTS.md and CLAUDE.md, @files in a request, and commands of the user's own.
int addInstructions(X51Text *prompt, X51Text *listing);     // how many files; either may be NULL
void createInstructions(X51Text *output);
void rememberNote(const char *note, X51Text *output);
void addMentions(Message *message, const char *words, X51Text *shown);      // the words as well
char *ownCommand(const char *line);                         // the request it stands for, NULL: it is none; the caller frees it
void listOwnCommands(X51Text *output);

// Hooks.c: commands of the user's that are run before and after tools, and at the end.
typedef struct { char **patterns; int count; } ToolPatterns;        // names, with a * at the end for all that begin so
void addPatterns(ToolPatterns *patterns, const char *text);
int patternsMatch(const ToolPatterns *patterns, const char *tool);
void loadHooks(X51Text *problems);
int countHooks(void);
void listHooks(X51Text *output);
int runHooksBefore(const char *tool, const char *input, X51Text *message);  // whether one of them forbids it: "(`COMMAND`): what it said"
void runHooksAfter(const char *tool, const char *input, int isError, X51Text *output);
void runHooksAtEnd(const char *reason);

// Servers.c: tools of others, by the Model Context Protocol.
typedef struct { char name[65], *remoteName, *description, *schema; int changesThings, server; } ServerTool;
void startServers(void);
void stopServers(void);
int countServers(void);
int countServerTools(void);
const ServerTool *serverToolAt(int index);
int callServerTool(int index, const X51Json *input, X51Text *output);       // whether it failed
void listServers(X51Text *output);
int askServerPrompt(const char *line, X51Text *text);       // 1: the request it stands for, -1: what went wrong, 0: it is none
#endif
