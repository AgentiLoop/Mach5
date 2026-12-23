// agent: an AI agent for the Terminal. You say what you want; a language model answers and works
// with tools on X51's files, and asks before it changes anything. It is AgentiLoop
// (AgentiLoopGo, and its twin in Rust) written anew in C for X51.
//
// The model runs elsewhere: at Anthropic, or at any server with OpenAI's Chat Completions, such as
// Ollama, LM Studio or oMLX on the Mac underneath, which is 10.0.51.1 from here.
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "X51.h"
#include "X51Http.h"
#include "X51Json.h"
#include "X51Screen.h"
#include "X51Secure.h"

#define TURN_LIMIT 50               // answers of the model to one request
#define RETRY_LIMIT 3
#define USUAL_OUTPUT_TOKENS 32768   // when the server does not say how many there may be
#define USUAL_COMPACTION 150000     // likewise: the input tokens from which the conversation is summarized
#define LONGEST_OUTPUT 30000        // of a tool, in bytes
#define LARGEST_FILE (4u << 20)
#define COMMAND_SECONDS 120
#define SETTINGS_FOLDER ".agentiloop"

static const char systemPrompt[] =
    "You are AgentiLoop, an autonomous coding agent. You run in the terminal of X51, a small Unix-style operating system "
    "of its own; it is not Linux, and only what is described here is there. "
    "Use the tools to inspect and change files and to run commands in the current working directory. "
    "Be concise. Prefer acting over asking. When the task is complete, reply with a short summary. "
    "The terminal shows plain text: write without Markdown. Beyond ASCII it has only accented Latin letters, box drawings and common signs, no emoji.\n"
    "The shell is X51's own sh. It has pipelines, redirection, &&, ||, if, while, for, case, functions and $(( )), but no here-documents, arrays or [[ ]]. "
    "The commands are in /System/Programs: list that folder to see which there are. The user's files are in /Home. ";

static const char compactionPrompt[] =
    "You compress conversation transcripts for an autonomous coding agent so it can continue with less context. "
    "Write a dense summary that preserves: the user's goals and constraints, decisions made, files and symbols touched (with paths), "
    "what has been verified to work, what failed and why, and any pending next steps. Do not add commentary. Output only the summary.";

static volatile int wasInterrupted;
static void noteInterrupt(int number) { wasInterrupted = 1; }

static void *mustHave(void *memory) {
    if (!memory) { fprintf(stderr, "agent: out of memory\n"); exit(1); }
    return memory;
}
static char *copyOf(const char *text) { return mustHave(strdup(text ? text : "")); }

enum Tone { ToneAnswer, ToneUser, ToneTool, ToneDetail, ToneQuiet, ToneProblem };
static void sayBytes(enum Tone tone, const char *bytes, size_t count);
static void say(enum Tone tone, const char *format, ...) __attribute__((format(printf, 2, 3)));
static void say(enum Tone tone, const char *format, ...) {
    char text[2048];
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(text, sizeof text, format, arguments);
    va_end(arguments);
    sayBytes(tone, text, length < (int)sizeof text ? (size_t)length : sizeof text - 1);
}
// Looks after the keys and the screen while something else goes on. Whether that should stop.
static int tend(void);
static int isFullScreen;

// MARK: - The conversation

enum BlockKind { BlockText, BlockCall, BlockResult };
typedef struct Block {
    enum BlockKind kind;
    char *text;                 // of a call: its input, as JSON
    char *identifier, *name;    // of a call; a result has the identifier of its call
    int isError;
    struct Block *next;
} Block;
typedef struct { int isAssistant; Block *blocks; } Message;

static Message *history;
static int messageCount, messageCapacity;

static Block *addBlock(Message *message, enum BlockKind kind, const char *text, const char *identifier, const char *name, int isError) {
    Block *block = mustHave(calloc(1, sizeof *block)), **link = &message->blocks;
    *block = (Block){ kind, copyOf(text), copyOf(identifier), copyOf(name), isError, NULL };
    while (*link) link = &(*link)->next;
    return *link = block;
}

static Message *addMessage(int isAssistant) {
    if (messageCount == messageCapacity) {
        messageCapacity = messageCapacity ? messageCapacity * 2 : 32;
        history = mustHave(realloc(history, (size_t)messageCapacity * sizeof *history));
    }
    history[messageCount] = (Message){ isAssistant, NULL };
    return &history[messageCount++];
}

static void forgetFrom(int first) {
    while (messageCount > first) {
        for (Block *block = history[--messageCount].blocks, *next; block; block = next) {
            next = block->next;
            free(block->text); free(block->identifier); free(block->name); free(block);
        }
    }
}

// Every call must have a result, or the next request is refused: what was stopped gets one that says so.
static void answerOpenCalls(void) {
    int last = messageCount - 1;
    while (last >= 0 && !history[last].isAssistant) last--;
    if (last < 0) return;
    for (const Block *call = history[last].blocks; call; call = call->next) {
        int isAnswered = 0;
        if (call->kind != BlockCall) continue;
        for (int index = last + 1; index < messageCount; index++) for (const Block *block = history[index].blocks; block; block = block->next) isAnswered |= block->kind == BlockResult && strcmp(block->identifier, call->identifier) == 0;
        if (isAnswered) continue;
        if (messageCount == last + 1) addMessage(0);
        addBlock(&history[last + 1], BlockResult, "Interrupted by user; execution may be incomplete. Do not assume changes were undone.", call->identifier, NULL, 1);
    }
}

// MARK: - Settings: the environment, and lines NAME=VALUE in ~/.agentiloop/env, as AgentiLoop has them

typedef struct { int isAnthropic, outputTokens, windowTokens, compactsAt; char address[512], key[1024], model[256]; } Service;
static Service service;

static int settingsPath(char *path, size_t capacity, const char *name) {
    const char *home = getenv("HOME");
    return (size_t)snprintf(path, capacity, "%s/" SETTINGS_FOLDER "%s", home ? home : "/Home", name) < capacity;
}

static void loadSettings(void) {
    char path[X51_LONGEST_PATH], *line = NULL;
    size_t capacity = 0;
    FILE *file = settingsPath(path, sizeof path, "/env") ? fopen(path, "r") : NULL;
    if (!file) return;
    while (getline(&line, &capacity, file) >= 0) {
        line[strcspn(line, "\r\n")] = 0;
        char *name = strncmp(line, "export ", 7) == 0 ? line + 7 : line, *value = strchr(name, '=');
        if (*name == '#' || !value) continue;
        *value++ = 0;
        size_t length = strlen(value);
        if (length > 1 && (*value == '"' || *value == '\'') && value[length - 1] == *value) { value[length - 1] = 0; value++; }
        setenv(name, value, 0);
    }
    free(line);
    fclose(file);
}

static const char *setting(const char *name) { const char *value = getenv(name); return value && *value ? value : NULL; }

static int chooseService(const char *address, const char *model) {
    const char *key = NULL, *place = address;
    // An address that is given is taken for a server with OpenAI's interface.
    if (!address && setting("ANTHROPIC_API_KEY")) {
        service.isAnthropic = 1;
        key = setting("ANTHROPIC_API_KEY");
        place = setting("ANTHROPIC_BASE_URL") ? setting("ANTHROPIC_BASE_URL") : "https://api.anthropic.com";
    } else if (address || setting("OPENAI_API_KEY") || setting("OPENAI_BASE_URL")) {
        key = setting("OPENAI_API_KEY");
        if (!place) place = setting("OPENAI_BASE_URL") ? setting("OPENAI_BASE_URL") : "https://api.openai.com/v1";
    } else return 0;
    strlcpy(service.address, place, sizeof service.address);
    for (size_t length = strlen(service.address); length && service.address[length - 1] == '/';) service.address[--length] = 0;
    for (size_t length = 0; key && *key && length + 1 < sizeof service.key; key++) if (*key > ' ') service.key[length++] = *key;   // without what pasting may have put in it
    if (!model) model = setting("AGENTILOOP_MODEL");
    strlcpy(service.model, model ? model : service.isAnthropic ? "claude-sonnet-5" : "", sizeof service.model);
    return 1;
}

// MARK: - Asking the model

typedef struct { int kind; X51Text text; char *identifier, *name; } Part;     // of the answer, while it comes; kind -1: not used
typedef struct {
    int status;
    X51Text line, other;            // the line that is coming; an answer that is no stream
    Part *parts;
    int partCount;
    char stopReason[32];
    unsigned inputTokens, outputTokens;
    X51Text problem;                // what went wrong; empty: nothing
    int isShown, hasShown;          // whether text is printed as it comes; whether any was
} Answer;

static uint32_t totalInput, totalOutput, requestCount, lastInputTokens;

static Part *partAt(Answer *answer, int index, int kind) {
    while (answer->partCount <= index) {
        answer->parts = mustHave(realloc(answer->parts, (size_t)(answer->partCount + 1) * sizeof *answer->parts));
        answer->parts[answer->partCount++] = (Part){ .kind = -1 };
    }
    if (kind >= 0) answer->parts[index].kind = kind;
    return &answer->parts[index];
}

static void replaceText(char **place, const char *text) { if (text && *text) { free(*place); *place = copyOf(text); } }

static void freeAnswer(Answer *answer) {
    for (int index = 0; index < answer->partCount; index++) { x51FreeText(&answer->parts[index].text); free(answer->parts[index].identifier); free(answer->parts[index].name); }
    free(answer->parts);
    x51FreeText(&answer->line); x51FreeText(&answer->other); x51FreeText(&answer->problem);
    memset(answer, 0, sizeof *answer);
}

static void takeWords(Answer *answer, Part *part, const char *words) {
    if (!words || !*words) return;
    x51AddText(&part->text, words);
    answer->hasShown = 1;
    if (answer->isShown) sayBytes(ToneAnswer, words, strlen(words));
}

static void takeProblem(Answer *answer, const X51Json *error) {
    const char *kind = x51JsonTextOf(error, "type"), *words = x51JsonTextOf(error, "message");
    if (!answer->problem.length) x51AddFormat(&answer->problem, "%s%s%s", kind ? kind : "", kind ? ": " : "", words ? words : "the server reports an error");
}

static void takeAnthropicEvent(Answer *answer, const X51Json *event) {
    const char *type = x51JsonTextOf(event, "type");
    const X51Json *delta = x51JsonMember(event, "delta"), *block = x51JsonMember(event, "content_block");
    int index = (int)x51JsonNumberOf(event, "index", 0);
    if (!type || index < 0 || index > 1000) return;
    if (strcmp(type, "message_start") == 0) {
        const X51Json *usage = x51JsonMember(x51JsonMember(event, "message"), "usage");
        answer->inputTokens = (unsigned)(x51JsonNumberOf(usage, "input_tokens", 0) + x51JsonNumberOf(usage, "cache_read_input_tokens", 0) + x51JsonNumberOf(usage, "cache_creation_input_tokens", 0));
    } else if (strcmp(type, "content_block_start") == 0) {
        const char *kind = x51JsonTextOf(block, "type");
        Part *part = partAt(answer, index, kind && strcmp(kind, "text") == 0 ? BlockText : kind && strcmp(kind, "tool_use") == 0 ? BlockCall : -1);
        replaceText(&part->identifier, x51JsonTextOf(block, "id"));
        replaceText(&part->name, x51JsonTextOf(block, "name"));
    } else if (strcmp(type, "content_block_delta") == 0 && index < answer->partCount) {
        Part *part = &answer->parts[index];
        if (part->kind == BlockText) takeWords(answer, part, x51JsonTextOf(delta, "text"));
        else if (part->kind == BlockCall && x51JsonTextOf(delta, "partial_json")) x51AddText(&part->text, x51JsonTextOf(delta, "partial_json"));
    } else if (strcmp(type, "message_delta") == 0) {
        const char *reason = x51JsonTextOf(delta, "stop_reason");
        if (reason) strlcpy(answer->stopReason, reason, sizeof answer->stopReason);
        answer->outputTokens = (unsigned)x51JsonNumberOf(x51JsonMember(event, "usage"), "output_tokens", 0);
    } else if (strcmp(type, "error") == 0) takeProblem(answer, x51JsonMember(event, "error"));
}

// The first part is the text; the calls come after it.
static void takeOpenAIEvent(Answer *answer, const X51Json *event) {
    const X51Json *usage = x51JsonMember(event, "usage"), *choices = x51JsonMember(event, "choices"), *choice = choices ? choices->first : NULL;
    const X51Json *delta = x51JsonMember(choice, "delta"), *calls = x51JsonMember(delta, "tool_calls");
    const char *reason = x51JsonTextOf(choice, "finish_reason");
    if (x51JsonMember(event, "error")) takeProblem(answer, x51JsonMember(event, "error"));
    if (usage && usage->kind == X51JsonObject) {
        answer->inputTokens = (unsigned)x51JsonNumberOf(usage, "prompt_tokens", 0);
        answer->outputTokens = (unsigned)x51JsonNumberOf(usage, "completion_tokens", 0);
    }
    if (reason) strlcpy(answer->stopReason, reason, sizeof answer->stopReason);
    if (x51JsonTextOf(delta, "content")) takeWords(answer, partAt(answer, 0, BlockText), x51JsonTextOf(delta, "content"));
    int position = 0;
    for (const X51Json *call = calls ? calls->first : NULL; call; call = call->next, position++) {
        const X51Json *function = x51JsonMember(call, "function");
        int index = (int)x51JsonNumberOf(call, "index", position);
        if (index < 0 || index > 1000) continue;
        const char *identifier = x51JsonTextOf(call, "id");
        // Some servers number every call 0 and tell them apart by the identifier alone.
        while (identifier && *identifier && index + 1 < answer->partCount && answer->parts[index + 1].identifier && strcmp(answer->parts[index + 1].identifier, identifier) != 0) index++;
        Part *part = partAt(answer, index + 1, BlockCall);
        replaceText(&part->identifier, identifier);
        replaceText(&part->name, x51JsonTextOf(function, "name"));
        if (x51JsonTextOf(function, "arguments")) x51AddText(&part->text, x51JsonTextOf(function, "arguments"));
    }
}

static void noteStatus(void *context, int status) { ((Answer *)context)->status = status; }

// The answer is a stream of events, each JSON on a line that begins with "data:".
static int takeBytes(void *context, const char *bytes, size_t count) {
    Answer *answer = context;
    if (answer->status != 200) { if (answer->other.length < 65536) x51AddBytes(&answer->other, bytes, count); return wasInterrupted; }
    while (count) {
        const char *end = memchr(bytes, '\n', count);
        size_t portion = end ? (size_t)(end - bytes) : count;
        x51AddBytes(&answer->line, bytes, portion);
        bytes += portion;
        count -= portion;
        if (!end) break;
        bytes++;
        count--;
        const char *line = x51TextOf(&answer->line);
        if (strncmp(line, "data:", 5) == 0) {
            line += 5 + strspn(line + 5, " ");
            size_t length = strcspn(line, "\r");
            X51Json *event = strncmp(line, "[DONE]", 6) == 0 ? NULL : x51ReadJson(line, length);
            if (event) { if (service.isAnthropic) takeAnthropicEvent(answer, event); else takeOpenAIEvent(answer, event); }
            else if (strncmp(line, "[DONE]", 6) != 0 && length && !answer->problem.length) x51AddText(&answer->problem, "the server sent something that is not JSON");
            x51FreeJson(event);
        }
        x51ClearText(&answer->line);
    }
    return tend();
}

static int takeWhole(void *context, const char *bytes, size_t count) { x51AddBytes(context, bytes, count); return wasInterrupted || ((X51Text *)context)->length > LARGEST_FILE; }

static char *serviceHeaders(void) {
    static char headers[1400];
    if (service.isAnthropic) snprintf(headers, sizeof headers, "Content-Type: application/json\r\nanthropic-version: 2023-06-01\r\nx-api-key: %s\r\n", service.key);
    else snprintf(headers, sizeof headers, "Content-Type: application/json\r\n%s%s%s", service.key[0] ? "Authorization: Bearer " : "", service.key, service.key[0] ? "\r\n" : "");
    return headers;
}

// Something else the server knows, NULL if it does not. The caller frees it.
static X51Json *askServer(const char *address, const char *body) {
    X51Text answer = { 0 };
    X51HttpRequest request = { .address = address, .headers = serviceHeaders(), .body = body, .bodyLength = body ? strlen(body) : 0, .patience = 15000, .context = &answer, .bodyReceived = takeWhole };
    int status = x51RequestHttp(&request);
    X51Json *result = status == 200 && answer.length ? x51ReadJson(answer.bytes, answer.length) : NULL;
    x51FreeText(&answer);
    return result;
}

static X51Json *listModels(void) {
    char address[600];
    snprintf(address, sizeof address, "%s%s", service.address, service.isAnthropic ? "/v1/models?limit=100" : "/models");
    return askServer(address, NULL);
}

// How much the model reads and writes at most, as far as the server says it.
static void learnLimits(void) {
    double window = 0, output = 0;
    if (service.outputTokens) return;
    X51Json *models = listModels();
    const X51Json *list = x51JsonMember(models, "data"), *model = list ? list->first : NULL;
    if (!service.model[0] && x51JsonTextOf(model, "id")) strlcpy(service.model, x51JsonTextOf(model, "id"), sizeof service.model);
    while (model && !(x51JsonTextOf(model, "id") && strcmp(x51JsonTextOf(model, "id"), service.model) == 0)) model = model->next;
    window = x51JsonNumberOf(model, "max_input_tokens", x51JsonNumberOf(model, "context_length", x51JsonNumberOf(model, "max_model_len", 0)));
    output = x51JsonNumberOf(model, "max_tokens", x51JsonNumberOf(x51JsonMember(model, "top_provider"), "max_completion_tokens", 0));
    x51FreeJson(models);
    size_t length = strlen(service.address);
    if (!service.isAnthropic && !window && length > 3 && strcmp(service.address + length - 3, "/v1") == 0) { // Ollama tells it elsewhere
        char address[600];
        X51Text body = { 0 };
        snprintf(address, sizeof address, "%.*s/api/show", (int)length - 3, service.address);
        x51AddText(&body, "{\"model\":");
        x51AddJsonText(&body, service.model);
        x51AddText(&body, "}");
        X51Json *shown = askServer(address, x51TextOf(&body));
        const X51Json *information = x51JsonMember(shown, "model_info");
        for (const X51Json *member = information ? information->first : NULL; member; member = member->next) {
            size_t nameLength = strlen(member->name);
            if (nameLength > 15 && strcmp(member->name + nameLength - 15, ".context_length") == 0) window = member->number;
        }
        x51FreeJson(shown);
        x51FreeText(&body);
    }
    service.windowTokens = window >= 1024 && window < 1e9 ? (int)window : 0;
    service.outputTokens = output >= 1 && output < 1e9 ? (int)output : USUAL_OUTPUT_TOKENS;
    service.compactsAt = service.windowTokens ? (int)(service.windowTokens * 0.8) : USUAL_COMPACTION;
}

// MARK: - Tools

typedef struct {
    const char *name, *description, *schema;
    int changesThings;
    int (*call)(const X51Json *input, X51Text *output);     // whether it failed; what it says either way
} Tool;

static int fail(X51Text *output, const char *what, int error) {
    x51AddFormat(output, "%s: %s", what, strerror(error));
    return 1;
}

static int missing(X51Text *output, const char *name) {
    x51AddFormat(output, "invalid input: missing field `%s`", name);
    return 1;
}

// The whole file, with a zero byte after it. 0 or an error.
static int readWholeFile(const char *path, X51Text *text) {
    struct X51FileInformation information;
    char bytes[8192];
    int file = open(path, O_RDONLY | O_CLOEXEC);
    if (file < 0) return errno;
    int status = x51DescriptorInformation(file, &information) == 0 && information.kind == X51KindDirectory ? EISDIR : information.kind != X51KindFile ? EINVAL : information.size > LARGEST_FILE ? X51ErrorFileTooLarge : 0;
    for (ssize_t count = 1; !status && count > 0;) {
        count = read(file, bytes, sizeof bytes);
        if (count < 0) status = errno; else x51AddBytes(text, bytes, (size_t)count);
    }
    close(file);
    if (!status && memchr(x51TextOf(text), 0, text->length)) status = X51ErrorNotExecutable;     // turned into words below
    return status;
}

static int failToRead(X51Text *output, const char *path, int error) {
    if (error != X51ErrorNotExecutable) return fail(output, path, error);
    x51AddFormat(output, "%s: it is not text", path);
    return 1;
}

// Beside the old one and then in its place, so that a file is never half written.
static int writeWholeFile(const char *path, const char *text, size_t length) {
    char newPath[X51_LONGEST_PATH];
    struct X51FileInformation information;
    int isThere = x51FileInformation(path, &information, 1) == 0;
    if (isThere && information.kind != X51KindFile) return information.kind == X51KindDirectory ? EISDIR : EINVAL;
    if ((size_t)snprintf(newPath, sizeof newPath, "%s.agent-new", path) >= sizeof newPath) return ENAMETOOLONG;
    int file = open(newPath, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, isThere ? (int)information.permissions : 0644);
    if (file < 0) return errno;
    int status = 0;
    for (size_t written = 0; !status && written < length;) {
        ssize_t count = write(file, text + written, length - written);
        if (count <= 0) status = errno; else written += (size_t)count;
    }
    close(file);
    if (!status && isThere) chmod(newPath, (int)information.permissions);
    if (!status && rename(newPath, path) < 0) status = errno;
    if (status) unlink(newPath);
    return status;
}

static int readFileTool(const X51Json *input, X51Text *output) {
    const char *path = x51JsonTextOf(input, "path");
    X51Text text = { 0 };
    int number = (int)x51JsonNumberOf(input, "first_line", 1), line = 1;
    if (!path) return missing(output, "path");
    int status = readWholeFile(path, &text);
    if (status) { x51FreeText(&text); return failToRead(output, path, status); }
    for (const char *place = x51TextOf(&text); *place; line++) {
        size_t length = strcspn(place, "\n");
        if (line >= number) {
            if (output->length + length > 2 * LONGEST_OUTPUT) { x51AddFormat(output, "[more follows: read on with first_line %d]", line); break; }
            x51AddFormat(output, "%5d|", line);
            x51AddBytes(output, place, length);
            x51AddText(output, "\n");
        }
        place += length + (place[length] == '\n');
    }
    if (!output->length) x51AddText(output, text.length ? "(the file has fewer lines)" : "(the file is empty)");
    x51FreeText(&text);
    return 0;
}

static int writeFileTool(const X51Json *input, X51Text *output) {
    const char *path = x51JsonTextOf(input, "path"), *content = x51JsonTextOf(input, "content");
    char folder[X51_LONGEST_PATH];
    if (!path) return missing(output, "path");
    if (!content) return missing(output, "content");
    if (strlcpy(folder, path, sizeof folder) >= sizeof folder) return fail(output, path, ENAMETOOLONG);
    for (char *slash = strchr(folder + 1, '/'); slash; slash = strchr(slash + 1, '/')) {
        *slash = 0;
        if (mkdir(folder, 0755) < 0 && errno != EEXIST) return fail(output, folder, errno);
        *slash = '/';
    }
    int status = writeWholeFile(path, content, strlen(content));
    if (status) return fail(output, path, status);
    x51AddFormat(output, "wrote %u bytes to %s", (unsigned)strlen(content), path);
    return 0;
}

static int editFileTool(const X51Json *input, X51Text *output) {
    const char *path = x51JsonTextOf(input, "path"), *old = x51JsonTextOf(input, "old_string"), *new = x51JsonTextOf(input, "new_string");
    int replacesAll = x51JsonIsTrue(input, "replace_all"), count = 0;
    X51Text text = { 0 }, changed = { 0 };
    if (!path) return missing(output, "path");
    if (!old || !*old) return missing(output, "old_string");
    if (!new) return missing(output, "new_string");
    int status = readWholeFile(path, &text);
    if (status) { x51FreeText(&text); return failToRead(output, path, status); }
    const char *place = x51TextOf(&text);
    for (const char *found; (found = strstr(place, old)); place = found + strlen(old)) {
        x51AddBytes(&changed, place, (size_t)(found - place));
        x51AddText(&changed, new);
        count++;
    }
    x51AddText(&changed, place);
    int isGood = count == 1 || (count && replacesAll);
    if (!count) x51AddText(output, "old_string not found");
    else if (!isGood) x51AddFormat(output, "old_string matched %d times; add context or set replace_all", count);
    else if (changed.hasFailed) { isGood = 0; fail(output, path, ENOMEM); }
    else if ((status = writeWholeFile(path, x51TextOf(&changed), changed.length))) { isGood = 0; fail(output, path, status); }
    else x51AddFormat(output, "replaced %d occurrence(s) in %s", count, path);
    x51FreeText(&text);
    x51FreeText(&changed);
    return !isGood;
}

static int compareNames(const void *left, const void *right) { return strcmp(*(char *const *)left, *(char *const *)right); }

static int listFolderTool(const X51Json *input, X51Text *output) {
    const char *path = x51JsonTextOf(input, "path");
    if (!path || !*path) path = ".";
    DIR *folder = opendir(path);
    struct dirent *entry;
    char **names = NULL;
    size_t count = 0;
    if (!folder) return fail(output, path, errno);
    while ((entry = readdir(folder))) {
        char name[sizeof entry->d_name + 2];
        snprintf(name, sizeof name, "%s%s", entry->d_name, entry->d_type == X51KindDirectory ? "/" : "");
        if (count % 64 == 0) names = mustHave(realloc(names, (count + 64) * sizeof *names));
        names[count++] = copyOf(name);
    }
    closedir(folder);
    if (count) qsort(names, count, sizeof *names, compareNames);
    for (size_t index = 0; index < count; index++) {
        x51AddFormat(output, "%s\n", names[index]);
        free(names[index]);
    }
    free(names);
    if (!count) x51AddText(output, "(the folder is empty)");
    return 0;
}

static int changeFolderTool(const X51Json *input, X51Text *output) {
    const char *path = x51JsonTextOf(input, "path");
    char here[X51_LONGEST_PATH];
    if (!path) return missing(output, "path");
    if (chdir(path) < 0) return fail(output, path, errno);
    x51AddFormat(output, "now in %s", getcwd(here, sizeof here) ? here : path);
    return 0;
}

// Runs a command in a group of its own, so that all of it can be stopped. Its exit status, -1: it was stopped.
static int runCommand(const char *command, int seconds, X51Text *output, int isShown) {
    int ends[2], status = 0;
    unsigned lost = 0;
    if (pipe(ends) < 0) { fail(output, "sh", errno); return -1; }
    fflush(stdout);
    pid_t child = fork();
    if (child < 0) { fail(output, "sh", errno); close(ends[0]); close(ends[1]); return -1; }
    if (child == 0) {
        char *const arguments[] = { "sh", "-c", (char *)command, NULL };
        setpgid(0, 0);
        signal(SIGINT, SIG_DFL);
        int nothing = open("/dev/null", O_RDONLY);
        dup2(nothing, 0); dup2(ends[1], 1); dup2(ends[1], 2);
        close(nothing); close(ends[0]); close(ends[1]);
        execvp("sh", arguments);
        _exit(127);
    }
    setpgid(child, child);
    close(ends[1]);
    uint32_t end = x51Milliseconds() + (uint32_t)seconds * 1000;
    int isStopped = 0, hasEnded = 0;
    while (!isStopped) {
        char bytes[4096];
        struct X51PollEntry entry = { ends[0], X51_POLL_READ, 0 };
        int remaining = (int)(end - x51Milliseconds()), longest = isFullScreen ? 50 : 200;
        tend();
        // Something it left running may hold on to the pipe: looks whether the shell itself is done.
        int ready = remaining > 0 && !wasInterrupted ? x51Poll(&entry, 1, hasEnded ? 0 : remaining < longest ? remaining : longest) : -1;
        if (remaining <= 0 || wasInterrupted) { isStopped = 1; break; }
        if (ready > 0) {
            ssize_t count = read(ends[0], bytes, sizeof bytes);
            if (count <= 0) break;
            for (ssize_t index = 0; index < count; index++) if (!bytes[index]) bytes[index] = '?';
            size_t room = output->length < LONGEST_OUTPUT ? LONGEST_OUTPUT - output->length : 0, kept = (size_t)count < room ? (size_t)count : room;
            x51AddBytes(output, bytes, kept);
            lost += (unsigned)((size_t)count - kept);
            if (isShown) sayBytes(ToneDetail, bytes, (size_t)count);
        } else if (hasEnded) break;
        else if (ready == 0 && waitpid(child, &status, WNOHANG) == child) hasEnded = 1;
    }
    close(ends[0]);
    if (isStopped) kill(-child, SIGKILL);
    while (!hasEnded && waitpid(child, &status, 0) < 0 && errno == EINTR) {}
    if (lost) x51AddFormat(output, "\n[%u more bytes]", lost);
    if (isStopped && !wasInterrupted) x51AddFormat(output, "\n[stopped after %d seconds]", seconds);
    return isStopped ? -1 : WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

static int runCommandTool(const X51Json *input, X51Text *output) {
    const char *command = x51JsonTextOf(input, "command");
    int seconds = (int)x51JsonNumberOf(input, "timeout_secs", COMMAND_SECONDS);
    if (!command) return missing(output, "command");
    int status = runCommand(command, seconds < 1 ? 1 : seconds > 3600 ? 3600 : seconds, output, 0);
    if (status > 0) x51AddFormat(output, "\n[exit status: %d]", status);
    if (!output->length) x51AddText(output, "(no output)");
    return status < 0;
}

#define TEXT_FIELD(name, about) "\"" name "\":{\"type\":\"string\",\"description\":\"" about "\"}"
static const Tool tools[] = {
    { "read_file", "Read a text file. Returns the contents with 1-based line numbers, each followed by |, which are not part of the file.",
      "{\"type\":\"object\",\"properties\":{" TEXT_FIELD("path", "File path, absolute or relative to the working directory") ",\"first_line\":{\"type\":\"integer\",\"default\":1}},\"required\":[\"path\"]}", 0, readFileTool },
    { "write_file", "Create or overwrite a file with the given content. Creates parent directories.",
      "{\"type\":\"object\",\"properties\":{" TEXT_FIELD("path", "File path") "," TEXT_FIELD("content", "The whole new content") "},\"required\":[\"path\",\"content\"]}", 1, writeFileTool },
    { "edit_file", "Replace an exact string in a file. old_string must match exactly once unless replace_all is true.",
      "{\"type\":\"object\",\"properties\":{" TEXT_FIELD("path", "File path") "," TEXT_FIELD("old_string", "What to replace, exactly as in the file") "," TEXT_FIELD("new_string", "What to put there")
      ",\"replace_all\":{\"type\":\"boolean\",\"default\":false}},\"required\":[\"path\",\"old_string\",\"new_string\"]}", 1, editFileTool },
    { "list_dir", "List the entries of a directory. Directories end with /.",
      "{\"type\":\"object\",\"properties\":{" TEXT_FIELD("path", "Directory, the working directory if left out") "}}", 0, listFolderTool },
    { "bash", "Run a command with X51's shell in the working directory and return what it prints.",
      "{\"type\":\"object\",\"properties\":{" TEXT_FIELD("command", "The command") ",\"timeout_secs\":{\"type\":\"integer\",\"default\":120}},\"required\":[\"command\"]}", 1, runCommandTool },
    { "change_dir", "Change the working directory for all later tool calls.",
      "{\"type\":\"object\",\"properties\":{" TEXT_FIELD("path", "Directory") "},\"required\":[\"path\"]}", 0, changeFolderTool }
};
#define TOOL_COUNT ((int)(sizeof tools / sizeof tools[0]))

// MARK: - The request

static void addAnthropicMessages(X51Text *body) {
    for (int index = 0; index < messageCount; index++) {
        x51AddFormat(body, "%s{\"role\":\"%s\",\"content\":[", index ? "," : "", history[index].isAssistant ? "assistant" : "user");
        for (const Block *block = history[index].blocks; block; block = block->next) {
            if (block != history[index].blocks) x51AddText(body, ",");
            if (block->kind == BlockText) { x51AddText(body, "{\"type\":\"text\",\"text\":"); x51AddJsonText(body, block->text); }
            else if (block->kind == BlockCall) {
                x51AddText(body, "{\"type\":\"tool_use\",\"id\":"); x51AddJsonText(body, block->identifier);
                x51AddText(body, ",\"name\":"); x51AddJsonText(body, block->name);
                x51AddText(body, ",\"input\":"); x51AddText(body, block->text);
            } else {
                x51AddText(body, "{\"type\":\"tool_result\",\"tool_use_id\":"); x51AddJsonText(body, block->identifier);
                x51AddText(body, ",\"content\":"); x51AddJsonText(body, block->text);
                if (block->isError) x51AddText(body, ",\"is_error\":true");
            }
            // The server keeps what it has read up to here, and the next request is cheaper.
            if (index == messageCount - 1 && !block->next) x51AddText(body, ",\"cache_control\":{\"type\":\"ephemeral\"}");
            x51AddText(body, "}");
        }
        x51AddText(body, "]}");
    }
}

static void addOpenAIMessages(X51Text *body) {
    for (int index = 0; index < messageCount; index++) {
        if (history[index].isAssistant) {
            X51Text words = { 0 };
            int callCount = 0;
            for (const Block *block = history[index].blocks; block; block = block->next) if (block->kind == BlockText) x51AddText(&words, block->text);
            x51AddText(body, ",{\"role\":\"assistant\",\"content\":");
            if (words.length) x51AddJsonText(body, words.bytes); else x51AddText(body, "null");
            for (const Block *block = history[index].blocks; block; block = block->next) {
                if (block->kind != BlockCall) continue;
                x51AddText(body, callCount++ ? ",{\"id\":" : ",\"tool_calls\":[{\"id\":"); x51AddJsonText(body, block->identifier);
                x51AddText(body, ",\"type\":\"function\",\"function\":{\"name\":"); x51AddJsonText(body, block->name);
                x51AddText(body, ",\"arguments\":"); x51AddJsonText(body, block->text);
                x51AddText(body, "}}");
            }
            x51AddText(body, callCount ? "]}" : "}");
            x51FreeText(&words);
            continue;
        }
        for (const Block *block = history[index].blocks; block; block = block->next) {
            if (block->kind == BlockResult) { x51AddText(body, ",{\"role\":\"tool\",\"tool_call_id\":"); x51AddJsonText(body, block->identifier); x51AddText(body, ",\"content\":"); }
            else x51AddText(body, ",{\"role\":\"user\",\"content\":");
            x51AddJsonText(body, block->text);
            x51AddText(body, "}");
        }
    }
}

// 0 if there is no room left for an answer.
static int writeRequest(X51Text *body, const char *system, int hasTools, int outputTokens) {
    X51Text rest = { 0 };
    x51AddText(&rest, ",\"messages\":[");
    if (service.isAnthropic) addAnthropicMessages(&rest);
    else { x51AddText(&rest, "{\"role\":\"system\",\"content\":"); x51AddJsonText(&rest, system); x51AddText(&rest, "}"); addOpenAIMessages(&rest); }
    x51AddText(&rest, "]");
    if (service.isAnthropic) {
        x51AddText(&rest, ",\"system\":[{\"type\":\"text\",\"text\":"); x51AddJsonText(&rest, system);
        x51AddText(&rest, ",\"cache_control\":{\"type\":\"ephemeral\"}}]");
    }
    for (int index = 0; hasTools && index < TOOL_COUNT; index++) {
        x51AddText(&rest, index ? "," : ",\"tools\":[");
        if (!service.isAnthropic) x51AddText(&rest, "{\"type\":\"function\",\"function\":");
        x51AddFormat(&rest, "{\"name\":\"%s\",\"description\":", tools[index].name); x51AddJsonText(&rest, tools[index].description);
        x51AddFormat(&rest, ",\"%s\":", service.isAnthropic ? "input_schema" : "parameters");
        x51AddText(&rest, tools[index].schema);
        x51AddText(&rest, service.isAnthropic ? "}" : "}}");
    }
    if (hasTools) x51AddText(&rest, "]");
    // A token is at least a byte or so, and mostly three or four: this errs on the safe side.
    int input = (int)(rest.length / 3) + 256, hasRoom = !service.windowTokens || input + 256 < service.windowTokens;
    if (outputTokens > service.outputTokens) outputTokens = service.outputTokens;
    if (service.windowTokens && outputTokens > service.windowTokens - input) outputTokens = service.windowTokens - input;
    x51AddText(body, "{\"model\":");
    x51AddJsonText(body, service.model);
    x51AddFormat(body, ",\"%s\":%d,\"stream\":true", strncmp(service.address, "https://api.openai.com", 22) == 0 ? "max_completion_tokens" : "max_tokens", outputTokens);
    if (!service.isAnthropic) x51AddText(body, ",\"stream_options\":{\"include_usage\":true}");
    x51AddBytes(body, x51TextOf(&rest), rest.length);
    x51AddText(body, "}");
    if (rest.hasFailed) body->hasFailed = 1;
    x51FreeText(&rest);
    return hasRoom;
}

static int isPassing(int status) { return status == 408 || status == 409 || status == 425 || status == 429 || (status >= 500 && status <= 504) || status == 529; }

// One answer of the model. What went wrong, if anything, is its problem; it may also have been interrupted.
static void askModel(const char *system, int hasTools, int outputTokens, int isShown, Answer *answer) {
    char address[600];
    X51Text body = { 0 };
    memset(answer, 0, sizeof *answer);
    if (!writeRequest(&body, system, hasTools, outputTokens)) x51AddFormat(&answer->problem, "the conversation no longer fits in the model's %d tokens; use /clear, or /compact earlier", service.windowTokens);
    if (body.hasFailed) x51AddText(&answer->problem, "out of memory");
    snprintf(address, sizeof address, "%s%s", service.address, service.isAnthropic ? "/v1/messages" : "/chat/completions");
    for (int attempt = 1; !answer->problem.length; attempt++) {
        X51HttpRequest request = { .address = address, .headers = serviceHeaders(), .body = x51TextOf(&body), .bodyLength = body.length, .patience = 600000,
                                   .context = answer, .answered = noteStatus, .bodyReceived = takeBytes };
        answer->isShown = isShown;
        int status = x51RequestHttp(&request);
        if (wasInterrupted || (status == 200 && !answer->problem.length)) break;
        int mayPass = status < 0 ? status == -X51ErrorTimedOut || status == -X51ErrorConnectionLost : isPassing(status);
        if (status == 200) mayPass = strstr(x51TextOf(&answer->problem), "overloaded") != NULL;
        else if (status < 0) x51AddFormat(&answer->problem, "%s: %s", service.address, status == -X51ErrorNotFound ? "there is no such computer" : status == -X51ErrorNotSecure ? x51SecureProblem() : strerror(-status));
        else {
            X51Json *said = answer->other.length ? x51ReadJson(answer->other.bytes, answer->other.length) : NULL;
            const X51Json *error = x51JsonMember(said, "error");
            const char *words = error && error->kind == X51JsonText ? error->text : x51JsonTextOf(error, "message");
            x51AddFormat(&answer->problem, "the server said %d: %.500s", status, words ? words : x51TextOf(&answer->other));
            if (status == 401 || status == 403) x51AddText(&answer->problem, " (the key is missing or wrong: agent --setup)");
            x51FreeJson(said);
        }
        // Once text has been shown a second try would show it twice.
        if (!mayPass || answer->hasShown || attempt > RETRY_LIMIT) break;
        say(ToneProblem, "[%s; trying again in %d s]\n", x51TextOf(&answer->problem), 1 << (attempt - 1));
        freeAnswer(answer);
        if (isFullScreen) for (int portion = 0; portion < 25 << (attempt - 1) && !tend(); portion++) x51Sleep(40);
        else x51Sleep(1000u << (attempt - 1));
        if (wasInterrupted) break;
    }
    x51FreeText(&body);
    requestCount++;
    totalInput += answer->inputTokens;
    totalOutput += answer->outputTokens;
}

// MARK: - Permission

static int allowsAll, isInteractive;
static int isAlwaysAllowed[TOOL_COUNT];

static int readAnswerLine(const char *question, char *line, int capacity) {
    fputs(question, stdout);
    fflush(stdout);
    if (!fgets(line, capacity, stdin)) return 0;
    line[strcspn(line, "\r\n")] = 0;
    return 1;
}

static void showInput(const X51Json *input) {
    for (const X51Json *member = input ? input->first : NULL; member; member = member->next) {
        X51Text text = { 0 }, safe = { 0 };
        if (member->kind == X51JsonText) x51AddText(&text, member->text); else x51AddJson(&text, member);
        x51AddFormat(&safe, "  %s: ", member->name);
        for (const char *character = x51TextOf(&text); *character; character++) { // nothing in it may steer the terminal
            if (*character == '\n') x51AddText(&safe, "\n    ");
            else x51AddBytes(&safe, (unsigned char)*character < ' ' || *character == 127 ? "?" : character, 1);
        }
        x51AddText(&safe, "\n");
        sayBytes(ToneDetail, x51TextOf(&safe), safe.length);
        x51FreeText(&text);
        x51FreeText(&safe);
    }
}

static int askOnScreen(const char *toolName);

static int mayRun(int index, const X51Json *input) {
    char question[96], line[64];
    if (!tools[index].changesThings || allowsAll || isAlwaysAllowed[index]) return 1;
    if (!isInteractive) return 0;
    say(ToneTool, "%s%s wants to run:\n", isFullScreen ? "" : "\n", tools[index].name);
    showInput(input);
    if (isFullScreen) {
        int choice = askOnScreen(tools[index].name);
        if (choice == 'a') isAlwaysAllowed[index] = 1;
        return choice == 'a' || choice == 'y';
    }
    snprintf(question, sizeof question, "Allow? [y]es / [n]o / [a]lways for %s: ", tools[index].name);
    if (!readAnswerLine(question, line, sizeof line)) return 0;
    int answer = tolower((unsigned char)line[strspn(line, " ")]);
    if (answer == 'a') isAlwaysAllowed[index] = 1;
    return answer == 'a' || answer == 'y';
}

// MARK: - The loop: ask, do what the model wants, tell it what came of that, and ask again

static void callTool(const Block *call, X51Text *output, int *hasFailed) {
    X51Json *input = x51ReadJson(call->text, strlen(call->text));
    const char *first = input && input->first && input->first->kind == X51JsonText ? input->first->text : "";
    int index = 0;
    while (index < TOOL_COUNT && strcmp(tools[index].name, call->name) != 0) index++;
    say(ToneTool, "[%s %.*s]\n", call->name, (int)(strcspn(first, "\n") < 60 ? strcspn(first, "\n") : 60), first);
    *hasFailed = 1;
    if (index == TOOL_COUNT) x51AddFormat(output, "invalid input: unknown tool `%s`", call->name);
    else if (!input || input->kind != X51JsonObject) x51AddText(output, "invalid input: it is not a JSON object");
    else if (!mayRun(index, input)) x51AddFormat(output, isInteractive ? "permission denied: user declined `%s`" : "permission denied: `%s` changes things, and nobody is there to ask; the user can allow it with --yes", call->name);
    else *hasFailed = tools[index].call(input, output);
    if (*hasFailed && !wasInterrupted) say(isFullScreen ? ToneProblem : ToneTool, "[%.*s]\n", (int)strcspn(x51TextOf(output), "\n"), x51TextOf(output));
    x51FreeJson(input);
}

static char *instructions;      // the system prompt with what is known of this place

static void prepareInstructions(void) {
    char here[X51_LONGEST_PATH];
    X51Text text = { 0 }, own = { 0 };
    x51AddText(&text, systemPrompt);
    x51AddFormat(&text, "\nThe working directory is %s.", getcwd(here, sizeof here) ? here : "unknown");
    if (readWholeFile("AGENTS.md", &own) == 0 && own.length && own.length < 65536) x51AddFormat(&text, "\n\nInstructions of this project (AGENTS.md):\n%s", own.bytes);
    x51FreeText(&own);
    free(instructions);
    instructions = copyOf(x51TextOf(&text));
    x51FreeText(&text);
}

static int reportProblem(const Answer *answer) {
    if (!answer->problem.length) return 0;
    say(ToneProblem, "%sagent: %s\n", answer->hasShown && !isFullScreen ? "\n" : "", answer->problem.bytes);
    return 1;
}

// Puts a summary in place of the conversation. Whether that worked.
static int compact(void) {
    X51Text transcript = { 0 };
    Answer answer;
    if (!messageCount) return 1;
    x51AddText(&transcript, "Summarize the following transcript.\n\n<transcript>\n");
    for (int index = 0; index < messageCount; index++) for (const Block *block = history[index].blocks; block; block = block->next) {
        const char *who = history[index].isAssistant ? "ASSISTANT" : "USER";
        if (block->kind == BlockText) x51AddFormat(&transcript, "%s: %s\n", who, block->text);
        else if (block->kind == BlockCall) x51AddFormat(&transcript, "%s -> tool %s %s\n", who, block->name, block->text);
        else x51AddFormat(&transcript, "tool %s: %.2000s\n", block->isError ? "error" : "result", block->text);
    }
    x51AddText(&transcript, "</transcript>");
    Message *kept = history;
    int keptCount = messageCount, keptCapacity = messageCapacity;
    history = NULL;
    messageCount = messageCapacity = 0;
    addBlock(addMessage(0), BlockText, x51TextOf(&transcript), NULL, NULL, 0);
    askModel(compactionPrompt, 0, 4096, 0, &answer);
    forgetFrom(0);
    free(history);
    history = kept;
    messageCount = keptCount;
    messageCapacity = keptCapacity;
    x51FreeText(&transcript);
    X51Text summary = { 0 };
    for (int index = 0; index < answer.partCount; index++) if (answer.parts[index].kind == BlockText) x51AddText(&summary, x51TextOf(&answer.parts[index].text));
    int isDone = !reportProblem(&answer) && !wasInterrupted && summary.length;
    if (isDone) {
        X51Text text = { 0 };
        x51AddFormat(&text, "[Context was compacted. Summary of the conversation so far:]\n%s", summary.bytes);
        say(ToneQuiet, "[%d messages were put into a summary]\n", messageCount);
        forgetFrom(0);
        addBlock(addMessage(0), BlockText, x51TextOf(&text), NULL, NULL, 0);
        addBlock(addMessage(1), BlockText, "Understood. I will continue from that summary.", NULL, NULL, 0);
        lastInputTokens = 0;
        x51FreeText(&text);
    }
    x51FreeText(&summary);
    freeAnswer(&answer);
    return isDone;
}

// Adds what the model said to the conversation. How many calls are in it, -1 if one cannot be read.
static int keepAnswer(Answer *answer) {
    Message message = { 1, NULL };
    int callCount = 0;
    for (int index = 0; index < answer->partCount; index++) {
        const Part *part = &answer->parts[index];
        if (part->kind == BlockText && part->text.length) addBlock(&message, BlockText, part->text.bytes, NULL, NULL, 0);
        if (part->kind != BlockCall || !part->name || wasInterrupted) continue;
        const char *text = x51TextOf(&part->text);
        if (!text[strspn(text, " \t\r\n")]) text = "{}";
        X51Json *input = x51ReadJson(text, strlen(text));
        char identifier[48];
        if (!input) {
            x51AddFormat(&answer->problem, strcmp(answer->stopReason, "max_tokens") == 0 || strcmp(answer->stopReason, "length") == 0
                         ? "the answer was too long and broke off within a %s call; ask for smaller steps" : "the model's %s call is not JSON", part->name);
            callCount = -1;
            break;
        }
        X51Text written = { 0 };
        x51AddJson(&written, input);
        snprintf(identifier, sizeof identifier, "call_%u_%d", (unsigned)requestCount, index);     // for a server that gives none
        addBlock(&message, BlockCall, x51TextOf(&written), part->identifier ? part->identifier : identifier, part->name, 0);
        x51FreeText(&written);
        x51FreeJson(input);
        callCount++;
    }
    if (callCount < 0) { // what was said before it still counts
        for (Block *block = message.blocks; block; block = block->next) if (block->kind == BlockCall) { block->kind = BlockText; free(block->text); block->text = copyOf("[a tool call that was not carried out]"); }
    }
    if (message.blocks) addMessage(1)->blocks = message.blocks;
    return callCount;
}

// Whether it was done.
static int runRequest(const char *words) {
    int isDone = 0;
    wasInterrupted = 0;
    learnLimits();
    if (!service.model[0]) { say(ToneProblem, "agent: %s gives no list of models; name one with -m\n", service.address); return 0; }
    if (lastInputTokens >= (uint32_t)service.compactsAt && !compact()) return 0;
    int before = messageCount;
    addBlock(addMessage(0), BlockText, words, NULL, NULL, 0);
    for (int turn = 0;; turn++) {
        Answer answer;
        if (turn == TURN_LIMIT) { say(ToneProblem, "agent: stopped after %d turns; say \"go on\" to continue\n", TURN_LIMIT); break; }
        askModel(instructions, 1, USUAL_OUTPUT_TOKENS, 1, &answer);
        if (answer.inputTokens) lastInputTokens = answer.inputTokens;
        if (strcmp(answer.stopReason, "refusal") == 0) {
            // Left in the conversation it would be sent again, and refused again, each time.
            say(ToneProblem, "agent: The model refused this request. The conversation starts anew.\n");
            forgetFrom(0);
            freeAnswer(&answer);
            break;
        }
        int callCount = answer.problem.length && !answer.hasShown ? 0 : keepAnswer(&answer);
        if (answer.hasShown) say(ToneAnswer, "\n");
        int hasFailed = reportProblem(&answer), hasNothing = !answer.partCount;
        freeAnswer(&answer);
        if (hasFailed || wasInterrupted) break;
        if (callCount <= 0) { isDone = 1; if (hasNothing) say(ToneQuiet, "(the model said nothing)\n"); break; }
        const Message *asked = &history[messageCount - 1];
        const Block *call = asked->blocks;
        for (Message *results = addMessage(0); call && !wasInterrupted; call = call->next) {
            X51Text output = { 0 };
            int isError;
            if (call->kind != BlockCall) continue;
            callTool(call, &output, &isError);
            if (!wasInterrupted) addBlock(results, BlockResult, x51TextOf(&output), call->identifier, NULL, isError);
            x51FreeText(&output);
        }
        if (wasInterrupted) break;
        if (lastInputTokens >= (uint32_t)service.compactsAt) {
            if (!compact()) break;
            addBlock(addMessage(0), BlockText, "Continue the task from the summary above.", NULL, NULL, 0);
        }
    }
    if (messageCount && !history[messageCount - 1].blocks) messageCount--;
    answerOpenCalls();
    // A request that got no answer at all is not sent again with the next one.
    if (!isDone && messageCount == before + 1 && !wasInterrupted) forgetFrom(before);
    if (wasInterrupted) say(ToneQuiet, "[interrupted]\n");
    return isDone;
}

// MARK: - Setting it up

static int readSecret(const char *question, char *line, int capacity) {
    struct X51TerminalSettings settings;
    int isTerminal = x51GetTerminalSettings(0, &settings) == 0;
    uint32_t flags = settings.flags;
    if (isTerminal) { settings.flags &= ~(uint32_t)X51_TERMINAL_ECHO; x51SetTerminalSettings(0, &settings); }
    int isRead = readAnswerLine(question, line, capacity);
    if (isTerminal) { settings.flags = flags; x51SetTerminalSettings(0, &settings); putchar('\n'); }
    return isRead;
}

static int setUp(void) {
    char choice[16], address[400] = "", key[1024] = "", model[200] = "", path[X51_LONGEST_PATH];
    puts("Where does the language model run?\n  1  Ollama, LM Studio, oMLX or another server with OpenAI's interface (on this Mac: 10.0.51.1)\n  2  Claude (Anthropic)\n  3  OpenAI");
    if (!readAnswerLine("Choice [1]: ", choice, sizeof choice)) return 1;
    int kind = choice[0] ? choice[0] - '0' : 1;
    if (kind < 1 || kind > 3) { fprintf(stderr, "agent: there is no such choice\n"); return 1; }
    if (kind == 1) {
        if (!readAnswerLine("Address [http://10.0.51.1:11434/v1]: ", address, sizeof address)) return 1;
        if (!address[0]) strcpy(address, "http://10.0.51.1:11434/v1");
    }
    if (!readSecret(kind == 1 ? "Key, if it wants one (it does not show): " : "Key (it does not show): ", key, sizeof key)) return 1;
    if (!readAnswerLine("Model [the usual one]: ", model, sizeof model)) return 1;
    settingsPath(path, sizeof path, "");
    mkdir(path, 0700);
    settingsPath(path, sizeof path, "/env");
    X51Text text = { 0 };
    if (key[0]) x51AddFormat(&text, "%s=%s\n", kind == 2 ? "ANTHROPIC_API_KEY" : "OPENAI_API_KEY", key);
    if (address[0]) x51AddFormat(&text, "OPENAI_BASE_URL=%s\n", address);
    if (model[0]) x51AddFormat(&text, "AGENTILOOP_MODEL=%s\n", model);
    unlink(path);
    int file = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (file < 0 || write(file, x51TextOf(&text), text.length) != (ssize_t)text.length) { perror(path); return 1; }
    close(file);
    x51FreeText(&text);
    printf("Kept in %s, which only you can read.\n", path);
    return 0;
}

// MARK: - What can be typed

static void showModels(void) {
    X51Json *models = listModels();
    const X51Json *list = x51JsonMember(models, "data");
    if (!list || !list->first) say(ToneQuiet, "The server gives no list of models.\n");
    for (const X51Json *model = list ? list->first : NULL; model; model = model->next) if (x51JsonTextOf(model, "id")) say(ToneQuiet, "%s %s\n", strcmp(x51JsonTextOf(model, "id"), service.model) == 0 ? "*" : " ", x51JsonTextOf(model, "id"));
    x51FreeJson(models);
}

static void useModel(const char *name) {
    strlcpy(service.model, name, sizeof service.model);
    service.outputTokens = 0;
    say(ToneQuiet, "Using %s.\n", service.model);
}

// What the user ran is part of the conversation too.
static void runOwnCommand(const char *command) {
    X51Text output = { 0 }, note = { 0 };
    wasInterrupted = 0;
    runCommand(command, 3600, &output, 1);
    x51AddFormat(&note, "I ran this shell command myself in the project folder:\n$ %s\n\n%s", command, output.length ? output.bytes : "(no output)");
    addBlock(addMessage(0), BlockText, x51TextOf(&note), NULL, NULL, 0);
    x51FreeText(&output);
    x51FreeText(&note);
}

static void clearTranscript(void);

// What was typed: a command of the agent's or the shell's, or a request. Whether that was the end.
static int followWords(char *words) {
    if (*words == '!') { if (words[1 + strspn(words + 1, " ")]) runOwnCommand(words + 1); }
    else if (*words != '/' || strchr(words + 1, '/')) runRequest(words);     // a path is no command
    else if (strcmp(words, "/quit") == 0 || strcmp(words, "/exit") == 0) return 1;
    else if (strcmp(words, "/clear") == 0) { forgetFrom(0); lastInputTokens = 0; prepareInstructions(); clearTranscript(); say(ToneQuiet, "The conversation starts anew.\n"); }
    else if (strcmp(words, "/compact") == 0) compact();
    else if (strcmp(words, "/models") == 0) showModels();
    else if (strncmp(words, "/model ", 7) == 0) useModel(words + 7 + strspn(words + 7, " "));
    else if (strcmp(words, "/usage") == 0) say(ToneQuiet, "%u requests, %u tokens read, %u written; the last request had %u.\n", (unsigned)requestCount, (unsigned)totalInput, (unsigned)totalOutput, (unsigned)lastInputTokens);
    else {
        say(ToneQuiet, "/clear       starts a new conversation\n/compact     puts a summary in place of this one\n/models      lists the server's models\n/model NAME  uses another\n/usage       tokens so far\n/quit        ends\n!COMMAND     runs a command yourself; the model sees what came of it\n");
        if (isFullScreen) say(ToneQuiet, "\nEnter sends, Option-Enter begins a new line, Escape stops an answer.\nPage Up, Page Down and the wheel scroll; Up and Down bring back what you said before.\n");
    }
    return 0;
}

static void converse(void) {
    char *line = NULL;
    size_t capacity = 0;
    learnLimits();
    printf("AgentiLoop for X51, with %s at %s.\nSay what you want. /help tells more, control-C stops an answer.\n", service.model[0] ? service.model : "no model", service.address);
    for (;;) {
        wasInterrupted = 0;
        fputs("\n> ", stdout);
        fflush(stdout);
        errno = 0;
        if (getline(&line, &capacity, stdin) < 0) {
            if (!wasInterrupted) break;
            fseek(stdin, 0, SEEK_CUR);      // it goes on after an interrupt
            continue;
        }
        line[strcspn(line, "\r\n")] = 0;
        char *words = line + strspn(line, " \t");
        if (*words && followWords(words)) break;
    }
    free(line);
}

// MARK: - The whole screen: the conversation, and below it a box to type in and a line that tells how things are

typedef struct { enum Tone tone; X51Text text; int rows, columns; } Line;   // rows: how many it takes with so many columns
static Line *lines;
static int lineCount, lineCapacity, isLineOpen;     // isLineOpen: what comes next goes on in the last one
static int scrolledUp, rowTotal;                    // rows
static X51Text draft;
static size_t draftPlace;
static char **said;                                 // the requests so far
static int saidCount, saidPlace;
static int isWorking, isQueued, isEnding, question; // question: 1 while one waits for its answer, which it then is
static const char *questionTool;
static int choiceRow, choiceColumns[4];
static uint32_t workBegan, lastShown;
static int isStale;

static const X51ScreenStyle tones[] = {
    [ToneAnswer] = { 0, 0, 0 }, [ToneUser] = { X51_PALETTE(4), 0, X51_MARK_BOLD }, [ToneTool] = { X51_PALETTE(6), 0, 0 },
    [ToneDetail] = { X51_PALETTE(7), 0, X51_MARK_DIM }, [ToneQuiet] = { X51_PALETTE(8), 0, 0 }, [ToneProblem] = { X51_PALETTE(1), 0, 0 }
};

static void addLine(enum Tone tone) {
    if (lineCount == lineCapacity) lines = mustHave(realloc(lines, (size_t)(lineCapacity = lineCapacity ? lineCapacity * 2 : 256) * sizeof *lines));
    lines[lineCount++] = (Line){ .tone = tone };
}

static void clearTranscript(void) {
    while (lineCount) x51FreeText(&lines[--lineCount].text);
    isLineOpen = scrolledUp = rowTotal = 0;
}

static void sayBytes(enum Tone tone, const char *bytes, size_t count) {
    if (!isFullScreen) {
        FILE *stream = tone == ToneProblem ? stderr : stdout;
        fwrite(bytes, 1, count, stream);
        fflush(stream);
        return;
    }
    if (lineCount && lines[lineCount - 1].tone != tone) {
        enum Tone last = lines[lineCount - 1].tone;
        isLineOpen = 0;
        // Room between what you say, what is answered and what is done.
        if (lines[lineCount - 1].text.length && (tone == ToneUser || last == ToneUser || tone == ToneAnswer || last == ToneAnswer)) addLine(tone);
    }
    while (count) {
        const char *end = memchr(bytes, '\n', count);
        size_t portion = end ? (size_t)(end - bytes) : count;
        if (!isLineOpen) addLine(tone);
        for (size_t index = 0; index < portion; index++) x51AddBytes(&lines[lineCount - 1].text, bytes[index] == '\t' ? "    " : &bytes[index], bytes[index] == '\t' ? 4 : bytes[index] != '\r');
        lines[lineCount - 1].columns = 0;
        isLineOpen = !end;
        bytes += portion + (end != NULL);
        count -= portion + (end != NULL);
    }
    isStale = 1;
}

// How many bytes of the text go in a row, broken between words if it can be; *next is where the one after it begins.
static size_t fitRow(const char *text, int columns, const char **next) {
    const char *place = text, *space = NULL;
    for (int used = 0; *place;) {
        const char *before = place;
        uint32_t letter = x51ReadLetter(&place);
        int width = letter < ' ' ? 1 : x51LetterWidth(letter);
        if (used + width > columns) {
            if (letter == ' ') { *next = place; return (size_t)(before - text); }
            if (space && space > text) { *next = space + 1; return (size_t)(space - text); }
            *next = before == text ? place : before;
            return (size_t)(*next - text);
        }
        if (letter == ' ') space = before;
        used += width;
    }
    *next = NULL;
    return (size_t)(place - text);
}

static int rowsOf(Line *line, int columns) {
    if (line->columns == columns) return line->rows;
    const char *place = x51TextOf(&line->text);
    line->columns = columns;
    for (line->rows = 0; place; line->rows++) fitRow(place, columns, &place);
    return line->rows;
}

static void showTranscript(int rows, int columns) {
    int total = 0;
    for (int index = 0; index < lineCount; index++) total += rowsOf(&lines[index], columns);
    if (scrolledUp && total > rowTotal) scrolledUp += total - rowTotal;     // stay on what is being read
    rowTotal = total;
    if (scrolledUp > total - rows) scrolledUp = total - rows;
    if (scrolledUp < 0) scrolledUp = 0;
    int row = total > rows ? rows - total + scrolledUp : 0;
    for (int index = 0; index < lineCount && row < rows; index++) {
        const char *place = x51TextOf(&lines[index].text);
        if (row + lines[index].rows <= 0) { row += lines[index].rows; continue; }
        for (; place && row < rows; row++) {
            const char *start = place;
            size_t length = fitRow(start, columns, &place);
            if (row < 0 || !length) continue;
            char *part = mustHave(strndup(start, length));
            x51PutText(row, 1, columns, part, tones[lines[index].tone]);
            free(part);
        }
    }
    if (total > rows && scrolledUp) {           // how far up
        int size = rows * rows / total > 1 ? rows * rows / total : 1, top = (rows - size) * (total - rows - scrolledUp) / (total - rows);
        x51FillScreen(top, x51ScreenColumns() - 1, size, 1, 0x2590, tones[ToneQuiet]);
    }
}

// Where the letter at `end` of the draft is in a box so wide; with `top` >= 0 also shows it, from that row of it on.
static void layDraft(size_t end, int columns, int *row, int *column, int top, int rows, int firstRow) {
    const char *place = x51TextOf(&draft), *start = place;
    *row = *column = 0;
    int y = 0, x = 0;
    for (;;) {
        const char *before = place;
        uint32_t letter = x51ReadLetter(&place);
        int width = letter == '\n' ? 0 : letter < ' ' ? 1 : x51LetterWidth(letter);
        if (x + width > columns || (x == columns && letter != '\n')) { y++; x = 0; }
        if ((size_t)(before - start) == end) { *row = y; *column = x; if (top < 0) return; }
        if (!letter) return;
        if (letter == '\n') { y++; x = 0; continue; }
        if (top >= 0 && y >= top && y < top + rows) {
            char bytes[5];
            x51WriteLetter(letter, bytes);
            x51PutText(firstRow + y - top, 4 + x, 2, bytes, tones[ToneAnswer]);
        }
        x += width;
    }
}

static void showAll(void) {
    static const char *const spinner[] = { "⠋", "⠙", "⠹", "⠸", "⠼", "⠴", "⠦", "⠧", "⠇", "⠏" };
    const X51ScreenStyle quiet = tones[ToneQuiet], frame = { question ? X51_PALETTE(3) : isWorking ? X51_PALETTE(8) : X51_PALETTE(4), 0, 0 };
    int columns = x51ScreenColumns(), rows = x51ScreenRows(), inside = columns - 6, caretRow, caretColumn, endRow, endColumn;
    char text[400], here[X51_LONGEST_PATH];
    if (inside < 8 || rows < 6) { x51ClearScreen(); x51PlaceCaret(-1, 0); x51ShowScreen(); return; }
    x51ClearScreen();
    layDraft(draft.length, inside, &endRow, &endColumn, -1, 0, 0);
    layDraft(draftPlace, inside, &caretRow, &caretColumn, -1, 0, 0);
    int most = rows / 3 > 1 ? rows / 3 : 1, boxRows = question ? 1 : endRow + 1 < most ? endRow + 1 : most, boxTop = rows - boxRows - 3;
    showTranscript(boxTop, columns - 2);
    x51PutFrame(boxTop, 0, boxRows + 2, columns, frame);
    if (question) {
        static const char *const choices[] = { " Yes ", " No ", " Always " };
        const X51ScreenStyle key = { X51_COLOR(0x101820), X51_PALETTE(3), 0 };
        snprintf(text, sizeof text, "Allow %s?", questionTool);
        int column = 2 + x51PutText(boxTop + 1, 2, columns - 4, text, (X51ScreenStyle){ X51_PALETTE(3), 0, X51_MARK_BOLD }) + 2;
        choiceRow = boxTop + 1;
        for (int index = 0; index < 3; index++) {
            choiceColumns[index] = column;
            int width = x51PutText(choiceRow, column, columns - 1 - column, choices[index], key);
            if (width > 1) x51PutText(choiceRow, column + 1, 1, choices[index] + 1, (X51ScreenStyle){ key.ink, key.paper, X51_MARK_UNDERLINED | X51_MARK_BOLD });
            column += width + 2;
        }
        choiceColumns[3] = column;
        x51PlaceCaret(-1, 0);
    } else {
        int top = caretRow >= boxRows ? caretRow - boxRows + 1 : 0, ignored;
        x51PutText(boxTop + 1, 2, 1, "❯", frame);
        if (!draft.length) x51PutText(boxTop + 1, 4, inside, isWorking ? "" : "Say what you want", (X51ScreenStyle){ X51_PALETTE(8), 0, X51_MARK_DIM });
        layDraft(draftPlace, inside, &ignored, &ignored, top, boxRows, boxTop + 1);
        x51PlaceCaret(boxTop + 1 + caretRow - top, 4 + caretColumn);
    }
    uint32_t passed = x51Milliseconds() - workBegan;
    if (question) snprintf(text, sizeof text, "y, n or a; Escape is no");
    else if (isWorking) snprintf(text, sizeof text, "%s %u s · Escape stops%s", spinner[passed / 100 % 10], (unsigned)(passed / 1000), isQueued ? " · sent when this is done" : "");
    else snprintf(text, sizeof text, "/help · control-D ends");
    int used = 2 + x51PutText(rows - 1, 1, columns - 2, text, quiet);
    if (scrolledUp) used += 3 + x51PutText(rows - 1, used + 1, columns - used - 2, "↓ more below", tones[ToneTool]);
    snprintf(text, sizeof text, "%s · %s · %u tokens", service.model[0] ? service.model : "no model", getcwd(here, sizeof here) ? here : "?", (unsigned)(totalInput + totalOutput));
    int width = 0;
    for (const char *place = text; *place;) width += x51LetterWidth(x51ReadLetter(&place));
    if (used + width + 1 <= columns) x51PutText(rows - 1, columns - width - 1, width, text, quiet);
    x51ShowScreen();
    lastShown = x51Milliseconds();
    isStale = 0;
}

// MARK: Typing

static void removeDraft(size_t from, size_t to) {
    if (from >= to) return;
    memmove(draft.bytes + from, draft.bytes + to, draft.length - to + 1);
    draft.length -= to - from;
    draftPlace = from;
}

static void insertDraft(const char *text) {
    char *rest = mustHave(strdup(x51TextOf(&draft) + draftPlace));
    size_t count = strlen(text);
    draft.length = draftPlace;
    x51AddText(&draft, text);
    x51AddText(&draft, rest);
    if (draft.hasFailed) mustHave(NULL);
    draftPlace += count;
    free(rest);
}

static size_t letterBefore(size_t place) { while (place && (draft.bytes[--place] & 0xC0) == 0x80) {} return place; }
static size_t letterAfter(size_t place) { while (place < draft.length && (draft.bytes[++place] & 0xC0) == 0x80) {} return place; }

static void setDraft(const char *text) {
    x51ClearText(&draft);
    draftPlace = 0;
    insertDraft(text);
}

// Up or down in the draft, or from its first or last row on to what was said before.
static void moveUpOrDown(int isDown) {
    int columns = x51ScreenColumns() - 6, row, column, lastRow, atRow, atColumn;
    layDraft(draftPlace, columns, &row, &column, -1, 0, 0);
    layDraft(draft.length, columns, &lastRow, &atColumn, -1, 0, 0);
    if (isDown ? row == lastRow : row == 0) {
        if (isDown ? saidPlace >= saidCount : saidPlace == 0) return;
        saidPlace += isDown ? 1 : -1;
        setDraft(saidPlace < saidCount ? said[saidPlace] : "");
        return;
    }
    size_t best = draftPlace;
    for (size_t place = 0;; place = letterAfter(place)) {
        layDraft(place, columns, &atRow, &atColumn, -1, 0, 0);
        if (atRow == row + (isDown ? 1 : -1) && atColumn <= column) best = place;
        if (place >= draft.length || atRow > row + 1) break;
    }
    draftPlace = best;
}

static void useKey(const X51ScreenEvent *event) {
    uint32_t key = event->key;
    int page = x51ScreenRows() - 6;
    if (question) {
        if (key == 'y' || key == 'Y' || key == 'n' || key == 'N' || key == 'a' || key == 'A') question = tolower((int)key);
        else if (key == X51KeyEscape) question = 'n';
        if (key != X51KeyPageUp && key != X51KeyPageDown) return;
    }
    if (event->modifiers & X51_MODIFIER_CONTROL && key < 128) {
        switch (key) {
        case 'a': draftPlace = 0; break;
        case 'e': draftPlace = draft.length; break;
        case 'b': draftPlace = letterBefore(draftPlace); break;
        case 'f': draftPlace = letterAfter(draftPlace); break;
        case 'u': removeDraft(0, draftPlace); break;
        case 'k': if (draftPlace < draft.length) { size_t place = draftPlace; removeDraft(place, draft.length); } break;
        case 'w': {
            size_t start = draftPlace;
            while (start && draft.bytes[start - 1] == ' ') start--;
            while (start && draft.bytes[start - 1] != ' ' && draft.bytes[start - 1] != '\n') start--;
            removeDraft(start, draftPlace);
            break;
        }
        case 'j': insertDraft("\n"); break;
        case 'd': if (!draft.length && !isWorking) isEnding = 1; else if (draftPlace < draft.length) removeDraft(draftPlace, letterAfter(draftPlace)); break;
        default: break;
        }
        return;
    }
    switch (key) {
    case X51KeyEnter:
        if (event->modifiers & X51_MODIFIER_OPTION) insertDraft("\n");
        else if (draft.length && x51TextOf(&draft)[strspn(x51TextOf(&draft), " \t\n")]) isQueued = 1;
        break;
    case X51KeyBackspace: if (draftPlace) removeDraft(letterBefore(draftPlace), draftPlace); break;
    case X51KeyDelete: if (draftPlace < draft.length) removeDraft(draftPlace, letterAfter(draftPlace)); break;
    case X51KeyLeft: draftPlace = letterBefore(draftPlace); break;
    case X51KeyRight: draftPlace = letterAfter(draftPlace); break;
    case X51KeyHome: draftPlace = 0; break;
    case X51KeyEnd: draftPlace = draft.length; break;
    case X51KeyUp: moveUpOrDown(0); break;
    case X51KeyDown: moveUpOrDown(1); break;
    case X51KeyPageUp: scrolledUp += page > 1 ? page : 1; break;
    case X51KeyPageDown: scrolledUp -= page > 1 ? page : 1; break;
    case X51KeyEscape: if (isWorking) wasInterrupted = 1; break;
    default:
        if (key >= ' ' && key < X51KeyEnter && !(event->modifiers & X51_MODIFIER_OPTION)) { char bytes[5]; x51WriteLetter(key, bytes); insertDraft(bytes); isQueued = 0; }
        break;
    }
}

static void takeEvent(const X51ScreenEvent *event) {
    isStale = 1;
    if (event->kind == X51EventKey) useKey(event);
    else if (event->kind == X51EventPaste && !question) { insertDraft(event->text); isQueued = 0; }
    else if (event->kind == X51EventEnd) { isEnding = wasInterrupted = 1; if (question) question = 'n'; }
    else if (event->kind == X51EventMouse) {
        if (event->key == X51MouseWheelUp) scrolledUp += 3;
        else if (event->key == X51MouseWheelDown) scrolledUp -= 3;
        else if (event->key == X51MousePress && question && event->row == choiceRow) {
            for (int index = 0; index < 3; index++) if (event->column >= choiceColumns[index] && event->column < choiceColumns[index + 1] - 2) question = "yna"[index];
        }
    }
}

static int tend(void) {
    X51ScreenEvent event;
    if (!isFullScreen) return wasInterrupted;
    while (!isEnding && x51ReadScreenEvent(&event, 0)) takeEvent(&event);
    uint32_t passed = x51Milliseconds() - lastShown;
    if (passed >= (isStale ? 40 : 100)) showAll();
    return wasInterrupted;
}

static int askOnScreen(const char *toolName) {
    X51ScreenEvent event;
    question = 1;
    questionTool = toolName;
    while (question == 1 && !wasInterrupted) {
        showAll();
        if (x51ReadScreenEvent(&event, -1)) takeEvent(&event);
    }
    int choice = wasInterrupted ? 'n' : question;
    question = 0;
    showAll();
    return choice;
}

static void converseOnScreen(void) {
    X51ScreenEvent event;
    isFullScreen = 1;
    x51WhileWaiting = tend;
    say(ToneQuiet, "AgentiLoop for X51, at %s.\nSay what you want. /help tells more.\n", service.address);
    isWorking = 1;
    workBegan = x51Milliseconds();
    showAll();
    learnLimits();
    isWorking = 0;
    while (!isEnding) {
        if (wasInterrupted) { // control-C: what is typed goes, or it is told how to end
            if (draft.length) setDraft(""); else say(ToneQuiet, "Control-D or /quit ends.\n");
            wasInterrupted = isQueued = 0;
        }
        if (!isQueued) {
            showAll();
            if (x51ReadScreenEvent(&event, -1)) takeEvent(&event);
            while (!isEnding && !isQueued && x51ReadScreenEvent(&event, 0)) takeEvent(&event);
            continue;
        }
        char *words = copyOf(x51TextOf(&draft)), *start = words + strspn(words, " \t\n");
        said = mustHave(realloc(said, (size_t)(saidCount + 1) * sizeof *said));
        said[saidCount++] = copyOf(start);
        saidPlace = saidCount;
        setDraft("");
        isQueued = scrolledUp = 0;
        sayBytes(ToneUser, start, strlen(start));
        say(ToneUser, "\n");
        isWorking = 1;
        workBegan = x51Milliseconds();
        showAll();
        isEnding |= followWords(start);
        isWorking = 0;
        if (wasInterrupted) isQueued = 0;
        wasInterrupted = 0;
        free(words);
    }
    x51CloseScreen();
    isFullScreen = 0;
    x51WhileWaiting = NULL;
}

// MARK: - Start

int main(int count, char **arguments) {
    const char *prompt = NULL, *address = NULL, *model = NULL;
    int isWrong = 0, isPlain = 0, wantsScreen = 0;
    for (int index = 1; index < count; index++) {
        const char *option = arguments[index], *value = index + 1 < count ? arguments[index + 1] : NULL;
        if (strcmp(option, "--setup") == 0) return setUp();
        if (strcmp(option, "--yes") == 0 || strcmp(option, "-y") == 0) allowsAll = 1;
        else if (strcmp(option, "--plain") == 0) { isPlain = 1; wantsScreen = 0; }
        else if (strcmp(option, "--tui") == 0) { wantsScreen = 1; isPlain = 0; }
        else if (strcmp(option, "-p") == 0 && value) { prompt = value; index++; }
        else if (strcmp(option, "-m") == 0 && value) { model = value; index++; }
        else if (strcmp(option, "-a") == 0 && value) { address = value; index++; }
        else isWrong = 1;
    }
    if (isWrong) { fprintf(stderr, "usage: agent [-p request] [-m model] [-a address] [--yes] [--tui | --plain]\n       agent --setup\n"); return 2; }
    loadSettings();
    isInteractive = isatty(0);
    if (!chooseService(address, model)) {
        if (!isInteractive || prompt) { fprintf(stderr, "agent: no model is set up; run agent --setup, or name a server with -a\n"); return 1; }
        if (setUp()) return 1;
        loadSettings();
        if (!chooseService(NULL, NULL)) return 1;
    }
    signal(SIGINT, noteInterrupt);
    prepareInstructions();
    int status = x51ControlNetwork(X51NetworkWait, 10000);
    if (status < 0) { fprintf(stderr, "agent: %s\n", strerror(-status)); return 1; }
    if (prompt) return !runRequest(prompt);
    if (!isPlain && x51OpenScreen(X51_SCREEN_MOUSE | X51_SCREEN_SIGNALS) == 0) converseOnScreen();
    else if (wantsScreen) { fprintf(stderr, "agent: --tui needs the whole screen of a Terminal\n"); return 1; }
    else converse();
    return 0;
}
