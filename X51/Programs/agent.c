// agent: an AI agent for the Terminal. You say what you want; a language model answers and works
// with tools on X51's files, and asks before it changes anything. It is AgentiLoop
// (AgentiLoopGo, and its twin in Rust) written anew in C for X51.
//
// The model runs elsewhere: at Anthropic, at OpenAI (also with the ChatGPT plan of Codex), or at any server
// with OpenAI's Chat Completions, such as Ollama, LM Studio or oMLX on the Mac underneath, which is 10.0.51.1 from here.
//
// Its tools for searching, patches and the web, the sessions, notes, hooks and the servers of
// others are in the folder Agent.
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
#include <time.h>
#include <unistd.h>
#include "Rows.h"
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
#define COMMAND_SECONDS 120
#define SETTINGS_FOLDER ".agentiloop"
#define VERSION "0.0.10"             // the AgentiLoop it corresponds to
#define MOST_SAID 1000              // requests that are kept for another time

static const char systemPrompt[] =
    "You are AgentiLoop, an autonomous coding agent. You run in the terminal of X51, a small Unix-style operating system "
    "of its own; it is not Linux, and only what is described here is there. "
    "Use the tools to inspect and change files and to run commands in the current working directory. "
    "Be concise. Prefer acting over asking. When the task is complete, reply with a short summary. "
    "Your replies are rendered as Markdown directly in the terminal: write Markdown (headings, lists, code fences for code) and it will be displayed styled. "
    "Never wrap an entire reply in a ```markdown fence, and never use a tool to \"render\" Markdown. "
    "Beyond ASCII the terminal has only accented Latin letters, box drawings and common signs, no emoji.\n"
    "The shell is X51's own sh. It has pipelines, redirection, &&, ||, if, while, for, case, functions and $(( )), but no here-documents, arrays or [[ ]]. "
    "The commands are in /System/Programs: list that folder to see which there are. The user's files are in /Home. ";

static const char compactionPrompt[] =
    "You compress conversation transcripts for an autonomous coding agent so it can continue with less context. "
    "Write a dense summary that preserves: the user's goals and constraints, decisions made, files and symbols touched (with paths), "
    "what has been verified to work, what failed and why, and any pending next steps. Do not add commentary. Output only the summary.";

volatile int wasInterrupted;
static volatile int wantsEnd;       // control-C, which on the whole screen is the end; Escape only stops an answer
static void noteInterrupt(int number) { wasInterrupted = wantsEnd = 1; }

void *mustHave(void *memory) {
    if (!memory) { fprintf(stderr, "agent: out of memory\n"); exit(1); }
    return memory;
}
char *copyOf(const char *text) { return mustHave(strdup(text ? text : "")); }

enum Tone { ToneAnswer, ToneUser, ToneTool, ToneToolProblem, ToneDetail, ToneQuiet, ToneProblem };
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
static void sayText(enum Tone tone, X51Text *text) { sayBytes(tone, x51TextOf(text), text->length); x51FreeText(text); }
static void sayRows(Rows *rows);
static void endEntry(void);         // on the whole screen what comes next stands for itself
static void noteChange(const char *path, const char *before, const char *after);
static void compareAllChanged(void);
int copyToClipboard(const char *text, int length);      // Toolkit.h, which has windows and all
char *readClipboard(int *length);
static int isFullScreen, isAskingPermission;
static char activity[64];           // what it is doing, for the line below
static char speed[96];              // of the last answer
static enum { OutputText, OutputJson, OutputEvents } outputForm;     // for programs that use this one: the result, or all that happens

// Something that happened, as a line of JSON.
static void endEvent(X51Text *event) {
    x51AddText(event, "}\n");
    fwrite(x51TextOf(event), 1, event->length, stdout);
    fflush(stdout);
    x51FreeText(event);
}

// MARK: - The conversation

Message *history;
int messageCount;
unsigned historyEpoch;
static int messageCapacity;

Block *addBlock(Message *message, enum BlockKind kind, const char *text, const char *identifier, const char *name, int isError) {
    Block *block = mustHave(calloc(1, sizeof *block)), **link = &message->blocks;
    *block = (Block){ kind, copyOf(text), copyOf(identifier), copyOf(name), isError, NULL };
    while (*link) link = &(*link)->next;
    return *link = block;
}

Message *addMessage(int isAssistant) {
    if (messageCount == messageCapacity) {
        messageCapacity = messageCapacity ? messageCapacity * 2 : 32;
        history = mustHave(realloc(history, (size_t)messageCapacity * sizeof *history));
    }
    history[messageCount] = (Message){ isAssistant, NULL };
    return &history[messageCount++];
}

void forgetFrom(int first) {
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

// isOAuth: Anthropic with a token of Claude Code; isCodex: OpenAI's backend of Codex, with the ChatGPT plan.
typedef struct { int isAnthropic, isOAuth, isCodex, hasResponses, outputTokens, windowTokens, compactsAt; char address[512], key[1024], model[256]; } Service;
static Service service;
static const char *providerName = "openai";
static int isGuest;                 // of a server that was named with -a: nothing of it is remembered
static int turnLimit = TURN_LIMIT, retryLimit = RETRY_LIMIT, compactsAt = -1;     // compactsAt: -1 as the model has it, 0 never

const char *agentPath(const char *name, char path[X51_LONGEST_PATH]) {
    const char *own = getenv("AGENTILOOP_HOME"), *home = getenv("HOME");
    if (own && *own) snprintf(path, X51_LONGEST_PATH, "%s%s%s", own, *name ? "/" : "", name);
    else snprintf(path, X51_LONGEST_PATH, "%s/" SETTINGS_FOLDER "%s%s", home ? home : "/Home", *name ? "/" : "", name);
    return path;
}

static void cutEnd(char *text) { for (size_t length = strlen(text); length && strchr(" \t\r\n", text[length - 1]);) text[--length] = 0; }

static void loadSettings(void) {
    char path[X51_LONGEST_PATH], *line = NULL;
    size_t capacity = 0;
    FILE *file = fopen(agentPath("env", path), "r");
    if (!file) return;
    while (getline(&line, &capacity, file) >= 0) {
        char *name = line + strspn(line, " \t"), *value = strchr(name, '=');
        if (*name == '#' || !value) continue;
        if (strncmp(name, "export ", 7) == 0) name += 7 + strspn(name + 7, " \t");
        *value++ = 0;
        cutEnd(name);
        value += strspn(value, " \t");
        cutEnd(value);
        size_t length = strlen(value);
        if (length > 1 && (*value == '"' || *value == '\'') && value[length - 1] == *value) { value[length - 1] = 0; value++; }
        if (*name && (!getenv(name) || !*getenv(name))) setenv(name, value, 1);
    }
    free(line);
    fclose(file);
}

static const char *setting(const char *name) { const char *value = getenv(name); return value && *value ? value : NULL; }

// settings.json, which the other AgentiLoops have too: the model that was chosen for each kind of
// server, and what the last conversation was started with.
static struct { char provider[16]; int screen, turnLimit, compactsAt; } last = { "", -1, 0, -1 };   // screen: -1 when it was not chosen
static char setUpAt[24];            // when the setup was done, if it was now

static X51Json *readSettings(void) {
    char path[X51_LONGEST_PATH];
    X51Text text = { 0 };
    X51Json *settings = readWholeFile(agentPath("settings.json", path), &text) == 0 ? x51ReadJson(x51TextOf(&text), text.length) : NULL;
    x51FreeText(&text);
    return settings;
}

static void loadLast(void) {
    X51Json *settings = readSettings();
    const X51Json *kept = x51JsonMember(settings, "last"), *screen = x51JsonMember(kept, "tui");
    if (x51JsonTextOf(kept, "provider")) strlcpy(last.provider, x51JsonTextOf(kept, "provider"), sizeof last.provider);
    if (screen && (screen->kind == X51JsonTrue || screen->kind == X51JsonFalse)) last.screen = screen->kind == X51JsonTrue;
    last.turnLimit = (int)x51JsonNumberOf(kept, "max_turns", 0);
    last.compactsAt = (int)x51JsonNumberOf(kept, "compact_at", -1);
    x51FreeJson(settings);
}

static void keepSettings(void) {
    static const char *const own[] = { "model", "models", "last", "setup" };
    char path[X51_LONGEST_PATH];
    X51Json *settings = readSettings();
    const X51Json *models = x51JsonMember(settings, "models"), *legacy = x51JsonMember(settings, "model"), *setup = x51JsonMember(settings, "setup");
    const int hasModel = !isGuest && service.model[0];
    X51Text text = { 0 };
    x51AddText(&text, "{\"model\":");
    if (hasModel && service.isAnthropic) x51AddJsonText(&text, service.model); else if (legacy) x51AddJson(&text, legacy); else x51AddText(&text, "null");
    x51AddText(&text, ",\"models\":{");
    int count = 0;
    if (hasModel) { x51AddJsonText(&text, providerName); x51AddText(&text, ":"); x51AddJsonText(&text, service.model); count++; }
    for (const X51Json *member = models ? models->first : NULL; member; member = member->next) {
        if (hasModel && strcmp(member->name, providerName) == 0) continue;
        x51AddText(&text, count++ ? "," : ""); x51AddJsonText(&text, member->name); x51AddText(&text, ":"); x51AddJson(&text, member);
    }
    x51AddText(&text, "},\"last\":{\"provider\":");
    if (last.provider[0]) x51AddJsonText(&text, last.provider); else x51AddText(&text, "null");
    if (last.screen >= 0) x51AddFormat(&text, ",\"tui\":%s", last.screen ? "true" : "false");
    if (last.turnLimit > 0) x51AddFormat(&text, ",\"max_turns\":%d", last.turnLimit); else x51AddText(&text, ",\"max_turns\":null");
    if (last.compactsAt >= 0) x51AddFormat(&text, ",\"compact_at\":%d", last.compactsAt); else x51AddText(&text, ",\"compact_at\":null");
    x51AddText(&text, "},\"setup\":");
    if (setUpAt[0]) x51AddFormat(&text, "{\"completed_at\":\"%s\",\"profile\":null,\"keychain\":[],\"user_env\":[]}", setUpAt);
    else if (setup) x51AddJson(&text, setup);
    else x51AddText(&text, "{\"completed_at\":null,\"profile\":null,\"keychain\":[],\"user_env\":[]}");
    for (const X51Json *member = settings ? settings->first : NULL; member; member = member->next) {
        int isOwn = 0;
        for (int index = 0; index < 4; index++) isOwn |= strcmp(member->name, own[index]) == 0;
        if (isOwn) continue;
        x51AddText(&text, ","); x51AddJsonText(&text, member->name); x51AddText(&text, ":"); x51AddJson(&text, member);
    }
    x51AddText(&text, "}\n");
    x51FreeJson(settings);
    mkdir(agentPath("", path), 0700);
    writeWholeFile(agentPath("settings.json", path), x51TextOf(&text), text.length);
    x51FreeText(&text);
}

// What oMLX itself has in ~/.omlx/settings.json. X51 does not see the Mac's: this is for a copy of it.
static int readOmlxSettings(int *port, char *key, size_t capacity) {
    char path[X51_LONGEST_PATH];
    X51Text text = { 0 };
    makeAbsolute("~/.omlx/settings.json", path);
    X51Json *settings = readWholeFile(path, &text) == 0 ? x51ReadJson(x51TextOf(&text), text.length) : NULL;
    const X51Json *access = x51JsonMember(settings, "auth");
    double number = x51JsonNumberOf(x51JsonMember(settings, "server"), "port", 0);
    *port = number > 0 && number <= 65535 && number == (int)number ? (int)number : 0;
    strlcpy(key, !x51JsonIsTrue(access, "skip_api_key_verification") && x51JsonTextOf(access, "api_key") ? x51JsonTextOf(access, "api_key") : "", capacity);
    int isThere = settings != NULL;
    x51FreeJson(settings);
    x51FreeText(&text);
    return isThere;
}

// MARK: - Subscriptions: Claude's by a token of Claude Code (`claude setup-token`), ChatGPT's by `codex login`
//
// With such a token it is sent as the vendor's own program is, as AgentiLoop does: the server takes it no other way.

#define CLAUDE_CODE_TOKEN "sk-ant-oat01-"
#define CLAUDE_CODE_BETA "claude-code-20250219,oauth-2025-04-20,prompt-caching-2024-07-31,extended-cache-ttl-2025-04-11"
#define CLAUDE_CODE_AGENT "claude-cli/2.1.999 (external, cli)"      // an older one is turned away for newer models
static const char claudeCodeBilling[] = "x-anthropic-billing-header: cc_version=2.1.999.391; cc_entrypoint=sdk-cli;";
static const char claudeCodeIdentity[] = "You are Claude Code, Anthropic's official CLI for Claude.";

#define CODEX_ADDRESS "https://chatgpt.com/backend-api/codex"
#define CODEX_TOKEN_ADDRESS "https://auth.openai.com/oauth/token"
#define CODEX_CLIENT "app_EMoamEEZ73f0CkXaXp7hrann"     // OpenAI's public client of the Codex CLI
#define CODEX_VERSION "0.154.0"                         // the backend wants one with every call
static const char codexIdentity[] = "You are Codex, based on GPT-5. You are running as a coding agent in the Codex CLI on a user's computer.";

static struct { char access[8192], refresh[2048], account[256]; } codex;     // the tokens of `codex login`
static char serverProblem[600];     // why the last question to the server gave nothing
static int takeWhole(void *context, const char *bytes, size_t count);

static const char *anthropicKey(void) { return setting("ANTHROPIC_API_KEY") ? setting("ANTHROPIC_API_KEY") : setting("ANTHROPIC_OAUTH_TOKEN"); }

// $CODEX_HOME/auth.json, or ~/.codex/auth.json. X51 does not see the Mac's: this is for a copy of it.
static const char *codexAuthPath(char path[X51_LONGEST_PATH]) {
    char wanted[X51_LONGEST_PATH];
    snprintf(wanted, sizeof wanted, "%s/auth.json", setting("CODEX_HOME") ? setting("CODEX_HOME") : "~/.codex");
    makeAbsolute(wanted, path);
    return path;
}

static X51Json *readCodexAuth(void) {
    char path[X51_LONGEST_PATH];
    X51Text text = { 0 };
    X51Json *root = readWholeFile(codexAuthPath(path), &text) == 0 ? x51ReadJson(x51TextOf(&text), text.length) : NULL;
    x51FreeText(&text);
    return root;
}

// Whether there are tokens; they are then in `codex`.
static int loadCodexTokens(void) {
    X51Json *root = readCodexAuth();
    const X51Json *tokens = x51JsonMember(root, "tokens");
    const char *access = x51JsonTextOf(tokens, "access_token"), *refresh = x51JsonTextOf(tokens, "refresh_token"), *account = x51JsonTextOf(tokens, "account_id");
    int isThere = access && *access && refresh && *refresh && account && *account;
    if (isThere) { strlcpy(codex.access, access, sizeof codex.access); strlcpy(codex.refresh, refresh, sizeof codex.refresh); strlcpy(codex.account, account, sizeof codex.account); }
    x51FreeJson(root);
    if (!isThere) { char path[X51_LONGEST_PATH]; snprintf(serverProblem, sizeof serverProblem, "%s not found or not signed in — run `codex login` first", codexAuthPath(path)); }
    return isThere;
}

// What a JSON web token says about itself, in its middle part (base64url).
static X51Json *readTokenClaims(const char *token) {
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    const char *start = strchr(token, '.'), *end = start ? strchr(start + 1, '.') : NULL;
    if (!end || strchr(end + 1, '.')) return NULL;
    X51Text decoded = { 0 };
    unsigned bits = 0, count = 0;
    for (const char *place = start + 1; place < end && *place != '='; place++) {
        const char *found = strchr(alphabet, *place);
        if (!found) { x51FreeText(&decoded); return NULL; }
        bits = (bits << 6 | (unsigned)(found - alphabet)) & 0xFFFFFF;
        if ((count += 6) >= 8) { char byte = (char)(bits >> (count -= 8)); x51AddBytes(&decoded, &byte, 1); }
    }
    X51Json *claims = decoded.length ? x51ReadJson(x51TextOf(&decoded), decoded.length) : NULL;
    x51FreeText(&decoded);
    return claims;
}

// New tokens for the refresh token. They are written back to auth.json with all else that is in it, so that
// Codex itself stays signed in. Whether that worked; why not is the server's problem.
static int refreshCodexTokens(void) {
    char path[X51_LONGEST_PATH];
    X51Text body = { 0 }, answer = { 0 }, kept = { 0 };
    x51AddText(&body, "{\"client_id\":\"" CODEX_CLIENT "\",\"grant_type\":\"refresh_token\",\"refresh_token\":"); x51AddJsonText(&body, codex.refresh);
    x51AddText(&body, ",\"scope\":\"openid profile email offline_access\"}");
    X51HttpRequest request = { .address = setting("AGENTILOOP_CODEX_TOKEN_URL") ? setting("AGENTILOOP_CODEX_TOKEN_URL") : CODEX_TOKEN_ADDRESS, .headers = "Content-Type: application/json\r\n",
                               .body = x51TextOf(&body), .bodyLength = body.length, .patience = 15000, .context = &answer, .bodyReceived = takeWhole };
    int status = x51RequestHttp(&request);
    X51Json *said = status == 200 ? x51ReadJson(x51TextOf(&answer), answer.length) : NULL, *root = NULL;
    const char *access = x51JsonTextOf(said, "access_token"), *refresh = x51JsonTextOf(said, "refresh_token"), *identity = x51JsonTextOf(said, "id_token");
    x51FreeText(&body);
    x51FreeText(&answer);
    if (status < 0) snprintf(serverProblem, sizeof serverProblem, "refreshing Codex token: %s", status == -X51ErrorNotSecure ? x51SecureProblem() : strerror(-status));
    else if (status != 200) snprintf(serverProblem, sizeof serverProblem, "codex token refresh failed (%d) — run `codex login` again", status);
    else if (!access || !*access) snprintf(serverProblem, sizeof serverProblem, "token refresh returned no access_token");
    if (status != 200 || !access || !*access) { x51FreeJson(said); return 0; }
    strlcpy(codex.access, access, sizeof codex.access);
    if (refresh && *refresh) strlcpy(codex.refresh, refresh, sizeof codex.refresh);
    X51Json *claims = readTokenClaims(codex.access);
    const char *account = x51JsonTextOf(x51JsonMember(claims, "https://api.openai.com/auth"), "chatgpt_account_id");
    if (account && *account) strlcpy(codex.account, account, sizeof codex.account);
    x51FreeJson(claims);
    root = readCodexAuth();
    const X51Json *tokens = x51JsonMember(root, "tokens");
    x51AddText(&kept, "{");
    for (const X51Json *member = root && root->kind == X51JsonObject ? root->first : NULL; member; member = member->next) {
        if (strcmp(member->name, "tokens") == 0) continue;
        x51AddJsonText(&kept, member->name); x51AddText(&kept, ":"); x51AddJson(&kept, member); x51AddText(&kept, ",");
    }
    x51AddText(&kept, "\"tokens\":{");
    for (const X51Json *member = tokens && tokens->kind == X51JsonObject ? tokens->first : NULL; member; member = member->next) {
        if (strcmp(member->name, "access_token") == 0 || strcmp(member->name, "refresh_token") == 0 || strcmp(member->name, "account_id") == 0 || (identity && strcmp(member->name, "id_token") == 0)) continue;
        x51AddJsonText(&kept, member->name); x51AddText(&kept, ":"); x51AddJson(&kept, member); x51AddText(&kept, ",");
    }
    if (identity) { x51AddText(&kept, "\"id_token\":"); x51AddJsonText(&kept, identity); x51AddText(&kept, ","); }
    x51AddText(&kept, "\"access_token\":"); x51AddJsonText(&kept, codex.access);
    x51AddText(&kept, ",\"refresh_token\":"); x51AddJsonText(&kept, codex.refresh);
    x51AddText(&kept, ",\"account_id\":"); x51AddJsonText(&kept, codex.account);
    x51AddText(&kept, "}}\n");
    int error = writeWholeFile(codexAuthPath(path), x51TextOf(&kept), kept.length);
    if (error) snprintf(serverProblem, sizeof serverProblem, "writing %s: %s", path, strerror(error));
    x51FreeText(&kept);
    x51FreeJson(root);
    x51FreeJson(said);
    return !error;
}

// The tokens for the next call, refreshed first if the access token ends within five minutes.
static int prepareCodexTokens(void) {
    if (!loadCodexTokens()) return 0;
    X51Json *claims = readTokenClaims(codex.access);
    const X51Json *end = x51JsonMember(claims, "exp");
    int isEnding = end && end->kind == X51JsonNumber && end->number < (double)time(NULL) + 300;
    x51FreeJson(claims);
    return !isEnding || refreshCodexTokens();
}

// What the Codex backend says went wrong.
static void describeCodexProblem(int status, const X51Text *text, X51Text *problem) {
    X51Json *said = text->length ? x51ReadJson(text->bytes, text->length) : NULL;
    const X51Json *error = x51JsonMember(said, "error"), *where = x51JsonTextOf(error, "type") || x51JsonTextOf(error, "message") ? error : said;
    const char *kind = x51JsonTextOf(where, "type"), *words = x51JsonTextOf(where, "message");
    if (!words || !*words) words = x51JsonTextOf(said, "detail");
    if (kind && strcmp(kind, "usage_limit_reached") == 0) {
        unsigned tenths = (unsigned)(x51JsonNumberOf(where, "resets_in_seconds", 0) / 360);
        x51AddFormat(problem, "codex %d: ChatGPT plan usage limit reached; resets in ~%u.%uh", status, tenths / 10, tenths % 10);
    } else x51AddFormat(problem, "codex %d: %.500s%s", status, words && *words ? words : x51TextOf(text), status == 401 ? " — run `codex login` again" : "");
    x51FreeJson(said);
}

// As it is written here, NULL if it is none.
static const char *isProvider(const char *name) {
    static const char *const names[] = { "anthropic", "openai", "omlx", "codex" };
    for (int index = 0; index < 4; index++) if (strcasecmp(name, names[index]) == 0) return names[index];
    return NULL;
}
static int hasCredentials(const char *provider) {
    if (strcmp(provider, "anthropic") == 0) return anthropicKey() != NULL;
    if (strcmp(provider, "openai") == 0) return setting("OPENAI_API_KEY") || setting("OPENAI_BASE_URL");
    if (strcmp(provider, "codex") == 0) return loadCodexTokens();
    return strcmp(provider, "omlx") == 0;
}

// `provider` is NULL for whichever has a key.
static int chooseService(const char *address, const char *model, const char *provider) {
    const char *key = NULL, *place = address;
    char port[64], omlxKey[256];
    // An address that is given is taken for a server with OpenAI's interface.
    if (provider ? strcmp(provider, "anthropic") == 0 : !address && anthropicKey()) {
        if (!(key = anthropicKey())) return 0;
        providerName = "anthropic";
        if (!place) place = setting("ANTHROPIC_BASE_URL") ? setting("ANTHROPIC_BASE_URL") : "https://api.anthropic.com";
    } else if (provider ? strcmp(provider, "omlx") == 0 : !address && !setting("OPENAI_API_KEY") && !setting("OPENAI_BASE_URL") && (setting("OMLX_BASE_URL") || setting("OMLX_PORT") || setting("OMLX_API_KEY"))) {
        int number;
        providerName = "omlx";
        readOmlxSettings(&number, omlxKey, sizeof omlxKey);
        key = setting("OMLX_API_KEY") ? setting("OMLX_API_KEY") : omlxKey;
        if (setting("OMLX_PORT")) snprintf(port, sizeof port, "http://10.0.51.1:%.8s/v1", setting("OMLX_PORT")); else snprintf(port, sizeof port, "http://10.0.51.1:%d/v1", number ? number : 8000);
        if (!place) place = setting("OMLX_BASE_URL") ? setting("OMLX_BASE_URL") : port;
    } else if (provider ? strcmp(provider, "codex") == 0 : !address && !setting("OPENAI_API_KEY") && !setting("OPENAI_BASE_URL") && loadCodexTokens()) {
        if (!loadCodexTokens()) return 0;
        providerName = "codex";
        if (!place) place = setting("AGENTILOOP_CODEX_URL") ? setting("AGENTILOOP_CODEX_URL") : CODEX_ADDRESS;
    } else if (address || setting("OPENAI_API_KEY") || setting("OPENAI_BASE_URL")) {
        providerName = "openai";
        key = setting("OPENAI_API_KEY");
        if (!place) place = setting("OPENAI_BASE_URL") ? setting("OPENAI_BASE_URL") : "https://api.openai.com/v1";
    } else return 0;
    memset(&service, 0, sizeof service);
    isGuest = address != NULL;
    service.isAnthropic = strcmp(providerName, "anthropic") == 0;
    service.isCodex = strcmp(providerName, "codex") == 0;
    strlcpy(service.address, place, sizeof service.address);
    for (size_t length = strlen(service.address); length && service.address[length - 1] == '/';) service.address[--length] = 0;
    // OpenAI's newer models take tools only by its Responses. Others may have them too, but not all do.
    int isOpenAI = strcmp(providerName, "openai") == 0 && strncmp(service.address, "https://api.openai.com", 22) == 0;
    service.hasResponses = isOpenAI || service.isCodex || (!service.isAnthropic && setting("AGENTILOOP_RESPONSES"));
    for (size_t length = 0; key && *key && length + 1 < sizeof service.key; key++) if (*key > ' ') service.key[length++] = *key;   // without what pasting may have put in it
    service.isOAuth = service.isAnthropic && strncmp(service.key, CLAUDE_CODE_TOKEN, strlen(CLAUDE_CODE_TOKEN)) == 0;
    X51Json *settings = readSettings();
    if (!model && !address) model = x51JsonTextOf(x51JsonMember(settings, "models"), providerName);
    if (!model && !address && service.isAnthropic) model = x51JsonTextOf(settings, "model");
    if (!model) model = setting("AGENTILOOP_MODEL");
    // Which models Codex has depends on the plan: the first of its list, then.
    strlcpy(service.model, model ? model : service.isAnthropic ? "claude-sonnet-5" : isOpenAI ? "gpt-4o-mini" : "", sizeof service.model);
    x51FreeJson(settings);
    return 1;
}

// MARK: - Asking the model

static int askInBox(const char *text, char *line, int capacity, int isSecret);

typedef struct { int kind; X51Text text; char *identifier, *name; } Part;     // of the answer, while it comes; kind -1: not used
typedef struct {
    int status;
    X51Text line, other;            // the line that is coming; an answer that is no stream
    Part *parts;
    int partCount;
    char stopReason[32];
    unsigned inputTokens, outputTokens, cacheRead, cacheWritten;
    uint32_t begun, firstAfter;     // milliseconds: when it was asked, and how long the first words took
    X51Text problem;                // what went wrong; empty: nothing
    int isShown, hasShown;          // whether text is printed as it comes; whether any was
} Answer;

static uint32_t totalInput, totalOutput, totalCacheRead, totalCacheWritten, requestCount, lastInputTokens;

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
    if (!answer->hasShown) { answer->firstAfter = x51Milliseconds() - answer->begun; if (answer->isShown) strcpy(activity, "Writing"); }
    answer->hasShown = 1;
    if (answer->isShown && outputForm == OutputEvents) { X51Text event = { 0 }; x51AddText(&event, "{\"type\":\"text_delta\",\"text\":"); x51AddJsonText(&event, words); endEvent(&event); }
    else if (answer->isShown && outputForm == OutputText) sayBytes(ToneAnswer, words, strlen(words));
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
        answer->cacheRead = (unsigned)x51JsonNumberOf(usage, "cache_read_input_tokens", 0);
        answer->cacheWritten = (unsigned)x51JsonNumberOf(usage, "cache_creation_input_tokens", 0);
        answer->inputTokens = (unsigned)x51JsonNumberOf(usage, "input_tokens", 0) + answer->cacheRead + answer->cacheWritten;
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
        static const char *const known[] = { "end_turn", "tool_use", "max_tokens", "stop_sequence", "refusal" };
        for (int one = 0; reason && one < 5; one++) if (strcmp(reason, known[one]) == 0) strcpy(answer->stopReason, reason);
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
        answer->cacheRead = (unsigned)x51JsonNumberOf(x51JsonMember(usage, "prompt_tokens_details"), "cached_tokens", 0);
    }
    if (reason) strlcpy(answer->stopReason, strcmp(reason, "stop") == 0 ? "end_turn" : strcmp(reason, "length") == 0 ? "max_tokens" : strcmp(reason, "tool_calls") == 0 || strcmp(reason, "function_call") == 0 ? "tool_use" : "other", sizeof answer->stopReason);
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

// OpenAI's Responses: every item of the answer has a number.
static void takeResponsesEvent(Answer *answer, const X51Json *event) {
    const char *type = x51JsonTextOf(event, "type");
    const X51Json *item = x51JsonMember(event, "item"), *whole = x51JsonMember(event, "response"), *usage = x51JsonMember(whole, "usage");
    int index = (int)x51JsonNumberOf(event, "output_index", 0);
    if (!type || index < 0 || index > 1000) return;
    if (strcmp(type, "response.output_text.delta") == 0) takeWords(answer, partAt(answer, index, BlockText), x51JsonTextOf(event, "delta"));
    else if (strcmp(type, "response.output_item.done") == 0 && x51JsonTextOf(item, "type")) {
        if (strcmp(x51JsonTextOf(item, "type"), "function_call") == 0) {
            Part *part = partAt(answer, index, BlockCall);
            replaceText(&part->identifier, x51JsonTextOf(item, "call_id") ? x51JsonTextOf(item, "call_id") : x51JsonTextOf(item, "id"));
            replaceText(&part->name, x51JsonTextOf(item, "name"));
            x51ClearText(&part->text);
            x51AddText(&part->text, x51JsonTextOf(item, "arguments") ? x51JsonTextOf(item, "arguments") : "");
        } else if (strcmp(x51JsonTextOf(item, "type"), "message") == 0) {       // if it did not come in pieces
            Part *part = partAt(answer, index, BlockText);
            const X51Json *content = x51JsonMember(item, "content");
            if (!part->text.length) for (const X51Json *one = content ? content->first : NULL; one; one = one->next) takeWords(answer, part, x51JsonTextOf(one, "text"));
        }
    } else if (strcmp(type, "response.completed") == 0 || strcmp(type, "response.incomplete") == 0) {
        const char *reason = x51JsonTextOf(x51JsonMember(whole, "incomplete_details"), "reason");
        answer->inputTokens = (unsigned)x51JsonNumberOf(usage, "input_tokens", 0);
        answer->outputTokens = (unsigned)x51JsonNumberOf(usage, "output_tokens", 0);
        answer->cacheRead = (unsigned)x51JsonNumberOf(x51JsonMember(usage, "input_tokens_details"), "cached_tokens", 0);
        strcpy(answer->stopReason, type[9] == 'c' ? "end_turn" : reason && strcmp(reason, "max_output_tokens") == 0 ? "max_tokens" : "other");
    } else if (strcmp(type, "response.failed") == 0) takeProblem(answer, x51JsonMember(whole, "error"));
    else if (strcmp(type, "error") == 0) takeProblem(answer, x51JsonTextOf(event, "message") ? event : x51JsonMember(event, "error"));
}

// One line of the stream of events.
static void takeLine(Answer *answer) {
    const char *line = x51TextOf(&answer->line);
    if (strncmp(line, "data:", 5) == 0) {
        line += 5 + strspn(line + 5, " ");
        size_t length = strcspn(line, "\r");
        X51Json *event = strncmp(line, "[DONE]", 6) == 0 ? NULL : x51ReadJson(line, length);
        if (event) { if (service.isAnthropic) takeAnthropicEvent(answer, event); else if (service.hasResponses) takeResponsesEvent(answer, event); else takeOpenAIEvent(answer, event); }
        else if (strncmp(line, "[DONE]", 6) != 0 && length && !answer->problem.length) x51AddText(&answer->problem, "the server sent something that is not JSON");
        x51FreeJson(event);
    }
    x51ClearText(&answer->line);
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
        takeLine(answer);
    }
    return tend();
}

static int takeWhole(void *context, const char *bytes, size_t count) { x51AddBytes(context, bytes, count); return wasInterrupted || ((X51Text *)context)->length > LARGEST_FILE; }

// isMessages: for the conversation itself, not for what else the server is asked.
static char *serviceHeaders(int isMessages) {
    static char headers[10000];
    if (service.isCodex) snprintf(headers, sizeof headers, "Authorization: Bearer %s\r\nchatgpt-account-id: %s\r\nopenai-beta: responses=v1\r\nUser-Agent: codex_cli_rs/" CODEX_VERSION "\r\n%s",
                                  codex.access, codex.account, isMessages ? "Content-Type: application/json\r\nAccept: text/event-stream\r\n" : "");
    else if (service.isOAuth) snprintf(headers, sizeof headers, "Content-Type: application/json\r\nanthropic-version: 2023-06-01\r\nAuthorization: Bearer %s\r\nanthropic-beta: %s\r\n%s", service.key, isMessages ? CLAUDE_CODE_BETA : "oauth-2025-04-20",
                                       isMessages ? "User-Agent: " CLAUDE_CODE_AGENT "\r\nx-app: cli\r\nAccept: application/json\r\nanthropic-dangerous-direct-browser-access: true\r\n" : "");
    else if (service.isAnthropic) snprintf(headers, sizeof headers, "Content-Type: application/json\r\nanthropic-version: 2023-06-01\r\nx-api-key: %s\r\n", service.key);
    else snprintf(headers, sizeof headers, "Content-Type: application/json\r\n%s%s%s", service.key[0] ? "Authorization: Bearer " : "", service.key, service.key[0] ? "\r\n" : "");
    return headers;
}

// Something else the server knows, NULL if it does not. The caller frees it.
static X51Json *askServer(const char *address, const char *body) {
    X51Text answer = { 0 };
    int status = 0;
    // Codex's tokens are refreshed once when the server no longer takes them.
    for (int attempt = 0; attempt < 2; attempt++) {
        if (service.isCodex && !(attempt ? refreshCodexTokens() : prepareCodexTokens())) { x51FreeText(&answer); return NULL; }
        x51ClearText(&answer);
        X51HttpRequest request = { .address = address, .headers = serviceHeaders(0), .body = body, .bodyLength = body ? strlen(body) : 0, .patience = 15000, .context = &answer, .bodyReceived = takeWhole };
        status = x51RequestHttp(&request);
        if (!service.isCodex || status != 401) break;
    }
    X51Json *result = answer.length ? x51ReadJson(answer.bytes, answer.length) : NULL;
    const char *words = x51JsonTextOf(x51JsonMember(result, "error"), "message");
    if (status < 0) snprintf(serverProblem, sizeof serverProblem, "%s: %s", address, status == -X51ErrorNotFound ? "there is no such computer" : status == -X51ErrorNotSecure ? x51SecureProblem() : strerror(-status));
    else if (status != 200 && service.isCodex) { X51Text said = { 0 }; describeCodexProblem(status, &answer, &said); snprintf(serverProblem, sizeof serverProblem, "%s", x51TextOf(&said)); x51FreeText(&said); }
    else if (status != 200) snprintf(serverProblem, sizeof serverProblem, "the server said %d: %.500s", status, words ? words : x51TextOf(&answer));
    else snprintf(serverProblem, sizeof serverProblem, "%s", result ? "" : "the server sent something that is not JSON");
    if (status != 200) { x51FreeJson(result); result = NULL; }
    x51FreeText(&answer);
    return result;
}

static X51Json *listModels(void) {
    char address[600];
    snprintf(address, sizeof address, "%s%s", service.address, service.isAnthropic ? "/v1/models?limit=100" : service.isCodex ? "/models?client_version=" CODEX_VERSION : "/models");
    return askServer(address, NULL);
}

typedef struct { char *name, *title; char date[11]; double created, window, output; } Model;
static Model *models;
static int modelCount;

static int compareModels(const void *left, const void *right) {        // the newest first
    const Model *first = left, *second = right;
    return first->created != second->created ? (first->created < second->created ? 1 : -1) : strcmp(first->name, second->name);
}
static void addModel(const char *name, const char *title) {
    if (modelCount % 32 == 0) models = mustHave(realloc(models, (size_t)(modelCount + 32) * sizeof *models));
    models[modelCount] = (Model){ .name = copyOf(name), .title = copyOf(title ? title : name) };
    modelCount++;
}

// The server's list. Whether it gave one, which can be empty.
static int readModels(void) {
    X51Json *answer = listModels();
    const X51Json *list = x51JsonMember(answer, service.isCodex ? "models" : "data");
    int position = 0;
    while (modelCount) { free(models[--modelCount].name); free(models[modelCount].title); }
    if (answer && service.isCodex && (!list || list->kind != X51JsonList)) { snprintf(serverProblem, sizeof serverProblem, "Codex /models reply has no `models` array"); x51FreeJson(answer); return 0; }
    for (const X51Json *one = list ? list->first : NULL; one; one = one->next, position++) {
        if (service.isCodex) {      // only those it may choose, by the server's order of them
            const char *slug = x51JsonTextOf(one, "slug"), *seen = x51JsonTextOf(one, "visibility");
            if (!slug || !*slug || !seen || strcmp(seen, "list") != 0) continue;
            addModel(slug, x51JsonTextOf(one, "display_name") && *x51JsonTextOf(one, "display_name") ? x51JsonTextOf(one, "display_name") : slug);
            models[modelCount - 1].created = -(x51JsonNumberOf(one, "priority", 1e12) * 1e5 + position);
            models[modelCount - 1].window = x51JsonNumberOf(one, "context_window", 0);
            continue;
        }
        if (!x51JsonTextOf(one, "id")) continue;
        addModel(x51JsonTextOf(one, "id"), x51JsonTextOf(one, "display_name"));
        Model *model = &models[modelCount - 1];
        model->created = x51JsonNumberOf(one, "created", 0);
        if (x51JsonTextOf(one, "created_at")) strlcpy(model->date, x51JsonTextOf(one, "created_at"), sizeof model->date);
        model->window = x51JsonNumberOf(one, "max_input_tokens", x51JsonNumberOf(one, "context_length", x51JsonNumberOf(one, "max_model_len", 0)));
        model->output = x51JsonNumberOf(one, "max_tokens", x51JsonNumberOf(x51JsonMember(one, "top_provider"), "max_completion_tokens", 0));
    }
    if (!service.isAnthropic && modelCount) qsort(models, (size_t)modelCount, sizeof *models, compareModels);     // Anthropic's are in order
    int isGood = answer != NULL;
    x51FreeJson(answer);
    return isGood;
}

// The number in a line of the list "- 400,000 context window".
static double numberBeside(const char *text, const char *label) {
    for (const char *line = text; *line; line += strcspn(line, "\n"), line += *line == '\n') {
        const char *start = line + strspn(line, " \t"), *end = line + strcspn(line, "\n"), *found = strstr(line, label);
        double number = 0;
        if (strncmp(start, "- ", 2) != 0 || !found || found >= end) continue;
        while (start < end && !isdigit((unsigned char)*start)) start++;
        for (; start < end && (isdigit((unsigned char)*start) || *start == ','); start++) if (*start != ',') number = number * 10 + *start - '0';
        return number;
    }
    return 0;
}

// OpenAI tells how much its models take only on the page about each, not in the list.
static void readPublishedLimits(double *window, double *output) {
    const char *name = service.model, *root = setting("AGENTILOOP_MODEL_DOCS") ? setting("AGENTILOOP_MODEL_DOCS") : "https://developers.openai.com/api/docs/models";
    size_t length = strlen(name);
    if (strncmp(name, "gpt-", 4) != 0 && strncmp(name, "chatgpt-", 8) != 0 && !(name[0] == 'o' && isdigit((unsigned char)name[1]))) return;
    if (name[strspn(name, "abcdefghijklmnopqrstuvwxyz0123456789.-")]) return;
    // One with a date, like o1-mini-2024-09-12, is on the page of its family.
    int hasDate = length > 11 && name[length - 11] == '-' && name[length - 6] == '-' && name[length - 3] == '-' && isdigit((unsigned char)name[length - 10]) && isdigit((unsigned char)name[length - 1]);
    for (int pass = 0; pass <= hasDate; pass++) {
        char address[700];
        X51Text page = { 0 };
        snprintf(address, sizeof address, "%s/%.*s.md", root, (int)(pass ? length - 11 : length), name);
        X51HttpRequest request = { .address = address, .patience = 15000, .context = &page, .bodyReceived = takeWhole };
        int status = x51RequestHttp(&request);
        const char *text = x51TextOf(&page);
        double most = numberBeside(text, "Maximum input tokens"), longest = numberBeside(text, "max output tokens");
        if (!most) most = numberBeside(text, "context window");
        x51FreeText(&page);
        if (status != 200) continue;
        if (most && longest) { if (!*window) *window = most; if (!*output) *output = longest; }
        return;
    }
}

// How much the model reads and writes at most, as far as the server says it.
static void learnLimits(void) {
    double window = 0, output = 0;
    if (service.outputTokens) return;
    readModels();
    if (!service.model[0] && modelCount) strlcpy(service.model, models[0].name, sizeof service.model);
    for (int index = 0; index < modelCount; index++) if (strcmp(models[index].name, service.model) == 0) { window = models[index].window; output = models[index].output; }
    if (service.isAnthropic && (!window || !output)) {
        char address[900];
        snprintf(address, sizeof address, "%s/v1/models/%s", service.address, service.model);
        X51Json *one = askServer(address, NULL);
        if (!window) window = x51JsonNumberOf(one, "max_input_tokens", 0);
        if (!output) output = x51JsonNumberOf(one, "max_tokens", 0);
        x51FreeJson(one);
    }
    size_t length = strlen(service.address);
    if (!service.isAnthropic && !window && length > 3 && strcmp(service.address + length - 3, "/v1") == 0 && strncmp(service.address, "https://api.openai.com", 22) != 0) { // Ollama tells it elsewhere
        char address[600];
        X51Text body = { 0 };
        snprintf(address, sizeof address, "%.*s/api/show", (int)length - 3, service.address);
        x51AddText(&body, "{\"model\":");
        x51AddJsonText(&body, service.model);
        x51AddText(&body, "}");
        X51Json *shown = askServer(address, x51TextOf(&body));
        const X51Json *information = x51JsonMember(shown, "model_info");
        const char *settings = x51JsonTextOf(shown, "parameters");
        for (const X51Json *member = information ? information->first : NULL; member; member = member->next) {
            size_t nameLength = strlen(member->name);
            if (nameLength > 15 && strcmp(member->name + nameLength - 15, ".context_length") == 0) window = member->number;
        }
        // It may have been set lower for this one.
        for (const char *line = settings; line && *line; line += strcspn(line, "\n"), line += *line == '\n') {
            line += strspn(line, " \t");
            if (strncmp(line, "num_ctx", 7) != 0) continue;
            double chosen = atoi(line + 7 + strspn(line + 7, " \t"));
            if (chosen > 0 && (!window || chosen < window)) window = chosen;
            break;
        }
        x51FreeJson(shown);
        x51FreeText(&body);
    }
    if (!service.isAnthropic && !service.isCodex && (!window || !output)) readPublishedLimits(&window, &output);
    service.windowTokens = window >= 1024 && window < 1e9 ? (int)window : 0;
    service.outputTokens = output >= 1 && output < 1e9 ? (int)output : USUAL_OUTPUT_TOKENS;
    service.compactsAt = compactsAt > 0 ? compactsAt : compactsAt == 0 ? 0x7FFFFFFF : service.windowTokens ? (int)(service.windowTokens * 0.8) : USUAL_COMPACTION;
}

// MARK: - Tools

typedef struct {
    const char *name, *description, *schema;
    int changesThings;
    int (*call)(const X51Json *input, X51Text *output);     // whether it failed; what it says either way
    int serverTool;             // of an MCP server: its number there and 1
    int isAlwaysAllowed;
} Tool;

int fail(X51Text *output, const char *what, int error) {
    x51AddFormat(output, "%s: %s", what, strerror(error));
    return 1;
}

int missing(X51Text *output, const char *name) {
    x51AddFormat(output, "invalid input: missing field `%s`", name);
    return 1;
}

// From the working directory, or from ~, and without . and ..
void makeAbsolute(const char *path, char full[X51_LONGEST_PATH]) {
    char whole[2 * X51_LONGEST_PATH] = "";
    size_t length = 0;
    if (*path == '~' && (!path[1] || path[1] == '/')) { strlcpy(whole, getenv("HOME") ? getenv("HOME") : "/Home", X51_LONGEST_PATH); path++; }
    else if (*path != '/' && !getcwd(whole, X51_LONGEST_PATH)) strcpy(whole, "/");
    strlcat(whole, "/", sizeof whole);
    strlcat(whole, path, sizeof whole);
    for (const char *place = whole; *place;) {
        size_t part = strcspn(place, "/");
        if (part == 2 && place[0] == '.' && place[1] == '.') { while (length && full[--length] != '/') {} }
        else if (part && !(part == 1 && *place == '.') && length + part + 2 < X51_LONGEST_PATH) { full[length++] = '/'; memcpy(full + length, place, part); length += part; }
        place += part + (place[part] == '/');
    }
    if (!length) full[length++] = '/';
    full[length] = 0;
}

int makeFoldersFor(const char *path) {
    char folder[X51_LONGEST_PATH];
    if (strlcpy(folder, path, sizeof folder) >= sizeof folder) return ENAMETOOLONG;
    for (char *slash = *folder ? strchr(folder + 1, '/') : NULL; slash; slash = strchr(slash + 1, '/')) {
        *slash = 0;
        if (mkdir(folder, 0755) < 0 && errno != EEXIST) return errno;
        *slash = '/';
    }
    return 0;
}

// The whole file, with a zero byte after it. 0 or an error.
int readWholeFile(const char *path, X51Text *text) { return readFileUpTo(path, text, LARGEST_FILE); }
int readFileUpTo(const char *path, X51Text *text, uint32_t limit) {
    struct X51FileInformation information;
    char bytes[8192];
    int file = open(path, O_RDONLY | O_CLOEXEC);
    if (file < 0) return errno;
    int status = x51DescriptorInformation(file, &information) == 0 && information.kind == X51KindDirectory ? EISDIR : information.kind != X51KindFile ? EINVAL : information.size > limit ? X51ErrorFileTooLarge : 0;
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
int writeWholeFile(const char *path, const char *text, size_t length) {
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
    char full[X51_LONGEST_PATH];
    if (!path) return missing(output, "path");
    if (!content) return missing(output, "content");
    int status = makeFoldersFor(path);
    if (!status) { recordUndo(path); status = writeWholeFile(path, content, strlen(content)); }
    if (status) return fail(output, path, status);
    makeAbsolute(path, full);
    x51AddFormat(output, "wrote %u bytes to %s", (unsigned)strlen(content), full);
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
    else if ((recordUndo(path), status = writeWholeFile(path, x51TextOf(&changed), changed.length))) { isGood = 0; fail(output, path, status); }
    else { char full[X51_LONGEST_PATH]; makeAbsolute(path, full); x51AddFormat(output, "replaced %d occurrence(s) in %s", count, full); }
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
    char here[X51_LONGEST_PATH], full[X51_LONGEST_PATH];
    if (!path) return missing(output, "path");
    path += strspn(path, " \t\n");
    if (!*path) { x51AddText(output, "no directory given"); return 1; }
    makeAbsolute(path, full);
    cutEnd(full);
    if (chdir(full) < 0) {
        if (errno != ENOTDIR) return fail(output, full, errno);
        x51AddFormat(output, "%s is not a directory", full);
        return 1;
    }
    x51AddFormat(output, "working directory is now %s", getcwd(here, sizeof here) ? here : full);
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
        signal(SIGPIPE, SIG_DFL);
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
            if (isShown) sayBytes(ToneQuiet, bytes, (size_t)count);
        } else if (hasEnded) break;
        else if (ready == 0 && waitpid(child, &status, WNOHANG) == child) hasEnded = 1;
    }
    close(ends[0]);
    if (isStopped) kill(-child, SIGKILL);
    while (!hasEnded && waitpid(child, &status, 0) < 0 && errno == EINTR) {}
    if (lost) {         // not within a letter
        size_t kept = output->length;
        while (kept && ((unsigned char)output->bytes[kept - 1] & 0xC0) == 0x80) kept--;
        if (kept && (unsigned char)output->bytes[kept - 1] >= 0xC0) {
            const unsigned char lead = (unsigned char)output->bytes[kept - 1];
            if (output->length - kept + 1 < (lead >= 0xF0 ? 4u : lead >= 0xE0 ? 3u : 2u)) { lost += (unsigned)(output->length - kept + 1); output->length = kept - 1; output->bytes[output->length] = 0; }
        }
        x51AddFormat(output, "\n…[%u more bytes]", lost);
    }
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

// The model's own list of what is to be done; each call has all of it.
static X51Text todos;
static int writeTodosTool(const X51Json *input, X51Text *output) {
    const X51Json *list = x51JsonMember(input, "todos");
    int count = 0, doneCount = 0, begunCount = 0;
    X51Text items = { 0 };
    if (!list || list->kind != X51JsonList) return missing(output, "todos");
    for (const X51Json *item = list->first; item && !output->length; item = item->next, count++) {
        const char *content = x51JsonTextOf(item, "content"), *status = x51JsonTextOf(item, "status");
        if (!content || !status) missing(output, content ? "status" : "content");
        else if (!content[strspn(content, " \t\n")]) x51AddText(output, "invalid input: every todo needs non-empty `content`");
        else if (strcmp(status, "pending") != 0 && strcmp(status, "in_progress") != 0 && strcmp(status, "completed") != 0) x51AddFormat(output, "invalid input: unknown status \"%s\" (use pending, in_progress or completed)", status);
        else {
            doneCount += *status == 'c';
            begunCount += *status == 'i';
            x51AddFormat(&items, "\n[%c] %s", *status == 'c' ? 'x' : *status == 'i' ? '~' : ' ', content);
        }
    }
    if (!output->length && begunCount > 1) x51AddText(output, "invalid input: only one todo may be in_progress at a time");
    int hasFailed = output->length > 0;
    if (!hasFailed) {
        x51ClearText(&todos);
        if (count) x51AddFormat(&todos, "todo list (%d/%d done):%s", doneCount, count, x51TextOf(&items));
        x51AddText(output, count ? todos.bytes : "todo list is empty");
    }
    x51FreeText(&items);
    return hasFailed;
}

static int runTaskTool(const X51Json *input, X51Text *output);

#define TEXT_FIELD(name, about) "\"" name "\":{\"type\":\"string\",\"description\":\"" about "\"}"
static const Tool ownTools[] = {
    { "read_file", "Read a text file. Returns the contents with 1-based line numbers, each followed by |, which are not part of the file.",
      "{\"type\":\"object\",\"properties\":{" TEXT_FIELD("path", "File path, absolute or relative to the working directory") ",\"first_line\":{\"type\":\"integer\",\"default\":1}},\"required\":[\"path\"]}", 0, readFileTool, 0, 0 },
    { "write_file", "Create or overwrite a file with the given content. Creates parent directories.",
      "{\"type\":\"object\",\"properties\":{" TEXT_FIELD("path", "File path") "," TEXT_FIELD("content", "The whole new content") "},\"required\":[\"path\",\"content\"]}", 1, writeFileTool, 0, 0 },
    { "edit_file", "Replace an exact string in a file. old_string must match exactly once unless replace_all is true.",
      "{\"type\":\"object\",\"properties\":{" TEXT_FIELD("path", "File path") "," TEXT_FIELD("old_string", "What to replace, exactly as in the file") "," TEXT_FIELD("new_string", "What to put there")
      ",\"replace_all\":{\"type\":\"boolean\",\"default\":false}},\"required\":[\"path\",\"old_string\",\"new_string\"]}", 1, editFileTool, 0, 0 },
    { "list_dir", "List the entries of a directory. Directories end with /.",
      "{\"type\":\"object\",\"properties\":{" TEXT_FIELD("path", "Directory, the working directory if left out") "}}", 0, listFolderTool, 0, 0 },
    { "bash", "Run a command with X51's shell in the working directory and return what it prints.",
      "{\"type\":\"object\",\"properties\":{" TEXT_FIELD("command", "The command") ",\"timeout_secs\":{\"type\":\"integer\",\"default\":120}},\"required\":[\"command\"]}", 1, runCommandTool, 0, 0 },
    { "change_dir", "Change the working directory for the rest of the session: later tool calls, relative paths and shell commands run there. Use it when the user asks to switch to another project or folder.",
      "{\"type\":\"object\",\"properties\":{" TEXT_FIELD("path", "Directory (absolute, relative to the working directory, or starting with ~)") "},\"required\":[\"path\"]}", 0, changeFolderTool, 0, 0 },
    { "glob", "Find files by name pattern, searching recursively and skipping .git, node_modules, target, anything listed in .gitignore and similar. * and ? match within one path segment, ** matches any number of directories, {a,b} offers alternatives. "
      "A pattern without / (like *.c) matches file names at any depth; one with / (like src/**/*.c) matches the path relative to path. Returns paths sorted by name.",
      "{\"type\":\"object\",\"properties\":{" TEXT_FIELD("pattern", "Glob, e.g. **/*.{c,h} or *.md") "," TEXT_FIELD("path", "Directory to search, the working directory if left out") "},\"required\":[\"pattern\"]}", 0, globTool, 0, 0 },
    { "grep", "Search file contents with a regular expression (RE2-style syntax). Searches recursively, skipping .git, node_modules, target, anything listed in .gitignore, binary and very large files. "
      "Returns path:line:text for each matching line (set context to also see surrounding lines). Use glob to restrict which files are searched (same syntax as the glob tool).",
      "{\"type\":\"object\",\"properties\":{" TEXT_FIELD("pattern", "Regular expression to look for") "," TEXT_FIELD("path", "File or directory to search, the working directory if left out") "," TEXT_FIELD("glob", "Only search files matching this glob, e.g. *.c")
      ",\"case_insensitive\":{\"type\":\"boolean\",\"default\":false},\"max_results\":{\"type\":\"integer\",\"description\":\"Maximum matching lines to return\",\"default\":200},\"context\":{\"type\":\"integer\",\"description\":\"Lines of context to show before and after each match (0-5). Context lines print as path-line-text, groups are separated by --\",\"default\":0}},\"required\":[\"pattern\"]}", 0, grepTool, 0, 0 },
    { "web_fetch", "Fetch an http(s) URL and return its text: HTML pages are converted to plain text, text, JSON and XML are returned as they are. Use it to read documentation or an API response. Follows redirects. Binary content is refused. Long pages are cut at max_chars.",
      "{\"type\":\"object\",\"properties\":{" TEXT_FIELD("url", "http:// or https:// URL") ",\"max_chars\":{\"type\":\"integer\",\"description\":\"Maximum characters to return\",\"default\":30000}},\"required\":[\"url\"]}", 1, fetchTool, 0, 0 },
    { "todo_write", "Keep a checklist for multi-step tasks. Each call REPLACES the whole list, so send every item every time. Mark an item in_progress before starting it (at most one at a time) and completed as soon as it is done. Use it for work with three or more steps; skip it for simple requests.",
      "{\"type\":\"object\",\"properties\":{\"todos\":{\"type\":\"array\",\"description\":\"The complete todo list\",\"items\":{\"type\":\"object\",\"properties\":{" TEXT_FIELD("content", "What needs doing, in the imperative")
      ",\"status\":{\"type\":\"string\",\"enum\":[\"pending\",\"in_progress\",\"completed\"]}},\"required\":[\"content\",\"status\"]}}},\"required\":[\"todos\"]}", 0, writeTodosTool, 0, 0 },
    { "task", "Run a sub-agent on a self-contained task and get back only its final answer. It starts with an empty conversation and has the same tools as you (except task), so use it for exploration or research whose intermediate steps would clutter this conversation: 'find every place X is used and summarize', 'check whether the tests cover Y'. "
      "The prompt must contain everything it needs: it cannot see this conversation. Say what to return. It cannot start further sub-agents.",
      "{\"type\":\"object\",\"properties\":{" TEXT_FIELD("prompt", "The complete, self-contained task, including what to return") "," TEXT_FIELD("description", "A few words naming the task, shown to the user") "},\"required\":[\"prompt\"]}", 0, runTaskTool, 0, 0 },
    { "apply_patch", "Apply a patch in Codex's format: '*** Begin Patch', then '*** Add File: <path>' (+ lines), '*** Delete File: <path>', or '*** Update File: <path>' (optional '*** Move to: <path>', then hunks starting with '@@' made of ' ' context, '-' removed and '+' added lines), then '*** End Patch'. "
      "Prefer it for multi-hunk or multi-file edits. All-or-nothing.",
      "{\"type\":\"object\",\"properties\":{" TEXT_FIELD("patch", "The full patch, '*** Begin Patch' to '*** End Patch'") "},\"required\":[\"patch\"]}", 1, patchTool, 0, 0 }
};
static Tool *tools;             // these and those of the servers
static int toolCount, isSubAgent, isPlanning;

static int compareTools(const void *left, const void *right) { return strcmp(((const Tool *)left)->name, ((const Tool *)right)->name); }

static void prepareTools(void) {
    int ownCount = (int)(sizeof ownTools / sizeof ownTools[0]);
    tools = mustHave(realloc(tools, (size_t)(ownCount + countServerTools()) * sizeof *tools));
    memcpy(tools, ownTools, sizeof ownTools);
    for (toolCount = ownCount; toolCount < ownCount + countServerTools(); toolCount++) {
        const ServerTool *other = serverToolAt(toolCount - ownCount);
        tools[toolCount] = (Tool){ other->name, other->description, other->schema, other->changesThings, NULL, toolCount - ownCount + 1, 0 };
    }
    qsort(tools, (size_t)toolCount, sizeof *tools, compareTools);     // always the same order, which the server's cache depends on
}

// A sub-agent has no others; patches are for the models that have learned them.
static int isOffered(const Tool *tool) {
    if (tool->call == runTaskTool) return !isSubAgent;
    return tool->call != patchTool || service.isCodex || strncmp(service.model, "gpt", 3) == 0 || strstr(service.model, "codex") != NULL;
}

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
            } else if (block->kind == BlockImage) {
                x51AddText(body, "{\"type\":\"image\",\"source\":{\"type\":\"base64\",\"media_type\":"); x51AddJsonText(body, block->name);
                x51AddFormat(body, ",\"data\":\"%s\"}", block->text);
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
        int hasImage = 0;
        for (const Block *block = history[index].blocks; block; block = block->next) hasImage |= block->kind == BlockImage;
        if (hasImage) {         // then all of it is one message in parts
            x51AddText(body, ",{\"role\":\"user\",\"content\":[");
            for (const Block *block = history[index].blocks; block; block = block->next) {
                if (block->kind == BlockText) { x51AddText(body, "{\"type\":\"text\",\"text\":"); x51AddJsonText(body, block->text); x51AddText(body, "}"); }
                else x51AddFormat(body, "{\"type\":\"image_url\",\"image_url\":{\"url\":\"data:%s;base64,%s\"}}", block->name, block->text);
                if (block->next) x51AddText(body, ",");
            }
            x51AddText(body, "]}");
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

static void addResponsesInput(X51Text *body) {
    int count = 0;
    for (int index = 0; index < messageCount; index++) for (const Block *block = history[index].blocks; block; block = block->next) {
        const char *role = history[index].isAssistant ? "assistant" : "user";
        if (count++) x51AddText(body, ",");
        if (block->kind == BlockCall) {
            x51AddText(body, "{\"type\":\"function_call\",\"call_id\":"); x51AddJsonText(body, block->identifier);
            x51AddText(body, ",\"name\":"); x51AddJsonText(body, block->name);
            x51AddText(body, ",\"arguments\":"); x51AddJsonText(body, block->text);
            x51AddText(body, "}");
        } else if (block->kind == BlockResult) {
            x51AddText(body, "{\"type\":\"function_call_output\",\"call_id\":"); x51AddJsonText(body, block->identifier);
            x51AddText(body, ",\"output\":"); x51AddJsonText(body, block->text);
            x51AddText(body, "}");
        } else if (block->kind == BlockImage) x51AddFormat(body, "{\"type\":\"message\",\"role\":\"%s\",\"content\":[{\"type\":\"input_image\",\"image_url\":\"data:%s;base64,%s\"}]}", role, block->name, block->text);
        else {
            x51AddFormat(body, "{\"type\":\"message\",\"role\":\"%s\",\"content\":[{\"type\":\"%s\",\"text\":", role, history[index].isAssistant ? "output_text" : "input_text"); x51AddJsonText(body, block->text);
            x51AddText(body, "}]}");
        }
    }
}

// 0 if there is no room left for an answer.
static int writeRequest(X51Text *body, const char *system, int hasTools, int outputTokens) {
    X51Text rest = { 0 };
    int count = 0;
    if (service.hasResponses) {
        x51AddText(&rest, ",\"instructions\":");
        if (service.isCodex) { X51Text whole = { 0 }; x51AddFormat(&whole, "%s\n\n%s", codexIdentity, system); x51AddJsonText(&rest, x51TextOf(&whole)); x51FreeText(&whole); }
        else x51AddJsonText(&rest, system);
    }
    x51AddText(&rest, service.hasResponses ? ",\"input\":[" : ",\"messages\":[");
    if (service.hasResponses) addResponsesInput(&rest);
    else if (service.isAnthropic) addAnthropicMessages(&rest);
    else { x51AddText(&rest, "{\"role\":\"system\",\"content\":"); x51AddJsonText(&rest, system); x51AddText(&rest, "}"); addOpenAIMessages(&rest); }
    x51AddText(&rest, "]");
    if (service.isAnthropic) {
        x51AddText(&rest, ",\"system\":[");
        if (service.isOAuth) { x51AddText(&rest, "{\"type\":\"text\",\"text\":"); x51AddJsonText(&rest, claudeCodeBilling); x51AddText(&rest, "},{\"type\":\"text\",\"text\":"); x51AddJsonText(&rest, claudeCodeIdentity); x51AddText(&rest, "},"); }
        x51AddText(&rest, "{\"type\":\"text\",\"text\":"); x51AddJsonText(&rest, system);
        x51AddText(&rest, ",\"cache_control\":{\"type\":\"ephemeral\"}}]");
    }
    for (int index = 0; hasTools && index < toolCount; index++) {
        if (!isOffered(&tools[index])) continue;
        x51AddText(&rest, count++ ? "," : ",\"tools\":[");
        if (!service.isAnthropic && !service.hasResponses) x51AddText(&rest, "{\"type\":\"function\",\"function\":");
        x51AddFormat(&rest, "{%s\"name\":\"%s\",\"description\":", service.hasResponses ? "\"type\":\"function\"," : "", tools[index].name); x51AddJsonText(&rest, tools[index].description);
        x51AddFormat(&rest, ",\"%s\":", service.isAnthropic ? "input_schema" : "parameters");
        x51AddText(&rest, tools[index].schema);
        x51AddText(&rest, service.isAnthropic || service.hasResponses ? "}" : "}}");
    }
    if (service.isCodex) x51AddText(&rest, count++ ? ",{\"type\":\"web_search\"}" : ",\"tools\":[{\"type\":\"web_search\"}");     // OpenAI's own, paid for by the plan
    if (count) x51AddText(&rest, "]");
    // A token is at least a byte or so, and mostly three or four: this errs on the safe side.
    int input = (int)(rest.length / 3) + 256, hasRoom = !service.windowTokens || input + 256 < service.windowTokens;
    if (outputTokens > service.outputTokens) outputTokens = service.outputTokens;
    if (service.windowTokens && outputTokens > service.windowTokens - input) outputTokens = service.windowTokens - input;
    x51AddText(body, "{\"model\":");
    x51AddJsonText(body, service.model);
    // The ChatGPT plan takes no limit of the answer, and thinks as hard as it is told.
    if (service.isCodex) {
        char effort[16];
        snprintf(effort, sizeof effort, "%s", setting("CODEX_REASONING_EFFORT") ? setting("CODEX_REASONING_EFFORT") : "medium");
        for (char *letter = effort; *letter; letter++) *letter = (char)tolower((unsigned char)*letter);
        x51AddText(body, ",\"stream\":true,\"store\":false,\"reasoning\":{\"effort\":"); x51AddJsonText(body, effort); x51AddText(body, "}");
    } else x51AddFormat(body, ",\"%s\":%d,\"stream\":true", service.hasResponses ? "max_output_tokens" : "max_tokens", outputTokens);
    if (service.hasResponses && !service.isCodex) { x51AddText(body, ",\"store\":false,\"prompt_cache_key\":"); x51AddJsonText(body, session.identifier); }
    else if (!service.isAnthropic && !service.isCodex) x51AddText(body, ",\"stream_options\":{\"include_usage\":true}");
    x51AddBytes(body, x51TextOf(&rest), rest.length);
    x51AddText(body, "}");
    if (rest.hasFailed) body->hasFailed = 1;
    x51FreeText(&rest);
    return hasRoom;
}

static int hasWithin(const char *text, const char *wanted);
static int firstLineOf(const char *text, int limit) {       // its length, of at most so many letters
    const char *place = text;
    for (int count = 0; *place && *place != '\n' && count < limit; count++) x51ReadLetter(&place);
    return (int)(place - text);
}

// Whether what went wrong may be over soon. A quota that is used up is not.
static int isPassing(int status, const char *problem) {
    static const char *const signs[] = { "overloaded", "rate limit", "rate_limit", "timed out", "timeout", "connection reset", "connection closed", "stream error" };
    if (hasWithin(problem, "usage limit") || hasWithin(problem, "connection refused")) return 0;
    if (status == -X51ErrorTimedOut || status == -X51ErrorConnectionLost || status == 408 || status == 409 || status == 425 || status == 429 || status == 500 || (status >= 502 && status <= 504) || status == 529) return 1;
    for (size_t index = 0; index < sizeof signs / sizeof signs[0]; index++) if (hasWithin(problem, signs[index])) return 1;
    return 0;
}

// One answer of the model. What went wrong, if anything, is its problem; it may also have been interrupted.
static void askModel(const char *system, int hasTools, int outputTokens, int isShown, Answer *answer) {
    char address[600];
    X51Text body = { 0 };
    const uint32_t begun = x51Milliseconds();
    memset(answer, 0, sizeof *answer);
    if (!writeRequest(&body, system, hasTools, outputTokens)) x51AddFormat(&answer->problem, "request input exceeds the model's context of %d tokens; /compact or /clear the conversation, reduce the prompt or tools, or use a model with a larger context", service.windowTokens);
    if (body.hasFailed) x51AddText(&answer->problem, "out of memory");
    snprintf(address, sizeof address, "%s%s", service.address, service.isAnthropic ? "/v1/messages" : service.isCodex ? "/responses?client_version=" CODEX_VERSION : service.hasResponses ? "/responses" : "/chat/completions");
    // Codex's tokens: fresh before the first try, refreshed once when the server no longer takes them.
    if (!answer->problem.length && service.isCodex && !prepareCodexTokens()) x51AddText(&answer->problem, serverProblem);
    for (int attempt = 1, hasRefreshed = 0; !answer->problem.length; attempt++) {
        const int seconds = attempt > 5 ? 30 : 1 << (attempt - 1);
        X51HttpRequest request = { .address = address, .headers = serviceHeaders(1), .body = x51TextOf(&body), .bodyLength = body.length, .patience = 600000,
                                   .context = answer, .answered = noteStatus, .bodyReceived = takeBytes };
        answer->isShown = isShown;
        answer->begun = begun;
        if (isShown) strcpy(activity, "Thinking");
        int status = x51RequestHttp(&request);
        if (status == 200 && answer->line.length && !wasInterrupted) takeLine(answer);        // the last one may have no end
        if (wasInterrupted || (status == 200 && !answer->problem.length)) break;
        if (status == 401 && service.isCodex && !hasRefreshed) {
            hasRefreshed = 1;
            attempt--;
            freeAnswer(answer);
            if (!refreshCodexTokens()) x51AddText(&answer->problem, serverProblem);
            continue;
        }
        if (status == 200) {}
        else if (status < 0 && answer->problem.length) {}
        else if (status < 0) x51AddFormat(&answer->problem, "%s: %s", service.address, status == -X51ErrorNotFound ? "there is no such computer" : status == -X51ErrorNotSecure ? x51SecureProblem() : strerror(-status));
        else if (service.isCodex) describeCodexProblem(status, &answer->other, &answer->problem);
        else {
            X51Json *said = answer->other.length ? x51ReadJson(answer->other.bytes, answer->other.length) : NULL;
            const X51Json *error = x51JsonMember(said, "error");
            const char *words = error && error->kind == X51JsonText ? error->text : x51JsonTextOf(error, "message");
            const char *kind = x51JsonTextOf(error, "type");
            x51AddFormat(&answer->problem, "%s %d%s%s%s: %.500s", providerName, status, kind ? " (" : "", kind ? kind : "", kind ? ")" : "", words ? words : x51TextOf(&answer->other));
            if (status == 401 || status == 403) x51AddText(&answer->problem, " (the key is missing or wrong: agent --setup)");
            x51FreeJson(said);
        }
        // Once text has been shown a second try would show it twice.
        if (!isPassing(status, x51TextOf(&answer->problem)) || (answer->hasShown && isShown) || attempt > retryLimit) break;
        if (outputForm == OutputEvents) { X51Text event = { 0 }; x51AddFormat(&event, "{\"type\":\"retry\",\"attempt\":%d,\"max_retries\":%d,\"delay_ms\":%d,\"error\":", attempt, retryLimit, 1000 * seconds); x51AddJsonText(&event, x51TextOf(&answer->problem)); endEvent(&event); }
        endEntry();
        const int firstLength = firstLineOf(x51TextOf(&answer->problem), 160);
        say(ToneProblem, "[retry %d/%d in %d s: %.*s%s]\n", attempt, retryLimit, seconds, firstLength, x51TextOf(&answer->problem), x51TextOf(&answer->problem)[firstLength] ? "…" : "");
        snprintf(activity, sizeof activity, "Retrying %d/%d", attempt, retryLimit);
        freeAnswer(answer);
        if (isFullScreen) for (int portion = 0; portion < 25 * seconds && !tend(); portion++) x51Sleep(40);
        else x51Sleep(1000u * (unsigned)seconds);
        if (wasInterrupted) break;
    }
    x51FreeText(&body);
    if (!answer->problem.length && !wasInterrupted) requestCount++;
    totalInput += answer->inputTokens;
    totalOutput += answer->outputTokens;
    totalCacheRead += answer->cacheRead;
    totalCacheWritten += answer->cacheWritten;
}

// Like "42.3 tok/s · ttft 0.61s · 312 tok in 7.9s".
static void noteSpeed(const Answer *answer, uint32_t passed) {
    uint32_t writing = answer->hasShown && passed > answer->firstAfter ? passed - answer->firstAfter : passed;
    speed[0] = 0;
    if (answer->outputTokens && writing) { unsigned tenths = (unsigned)((uint64_t)answer->outputTokens * 10000 / writing); snprintf(speed, sizeof speed, "%u.%u tok/s · ", tenths / 10, tenths % 10); }
    size_t length = strlen(speed);
    if (answer->hasShown) snprintf(speed + length, sizeof speed - length, "ttft %u.%02us · ", (unsigned)(answer->firstAfter / 1000), (unsigned)(answer->firstAfter % 1000 / 10));
    length = strlen(speed);
    snprintf(speed + length, sizeof speed - length, "%u tok in %u.%us", answer->outputTokens, (unsigned)(passed / 1000), (unsigned)(passed % 1000 / 100));
}

// MARK: - Permission

static int allowsAll, isInteractive;
static ToolPatterns allowed, forbidden;     // --allow-tool, --deny-tool

// The next line of what is typed or comes in, without its end. 0: there is none, or control-C came first,
// which the library's own reading would not let through.
static int readTyped(X51Text *line) {
    static char bytes[4096];
    static size_t place, count;
    x51ClearText(line);
    for (;;) {
        while (place < count) {
            char character = bytes[place++];
            if (character == '\n') { while (line->length && line->bytes[line->length - 1] == '\r') line->bytes[--line->length] = 0; return 1; }
            if (character) x51AddBytes(line, &character, 1);
        }
        ssize_t length = read(0, bytes, sizeof bytes);
        if (length < 0 && errno == EINTR && !wasInterrupted) continue;
        if (length <= 0) return length == 0 && line->length;
        place = 0;
        count = (size_t)length;
    }
}

static int readAnswerLine(const char *question, char *line, int capacity) {
    if (isFullScreen) return askInBox(question, line, capacity, 0);
    fputs(question, stdout);
    fflush(stdout);
    X51Text typed = { 0 };
    int isRead = readTyped(&typed);
    strlcpy(line, x51TextOf(&typed), (size_t)capacity);
    if (typed.length) memset(typed.bytes, 0, typed.length);     // it may be a key
    x51FreeText(&typed);
    return isRead;
}

static void addInput(X51Text *safe, const X51Json *input) {
    for (const X51Json *member = input ? input->first : NULL; member; member = member->next) {
        X51Text text = { 0 };
        if (member->kind == X51JsonText) x51AddText(&text, member->text); else x51AddJson(&text, member);
        x51AddFormat(safe, "  %s: ", member->name);
        for (const char *character = x51TextOf(&text); *character; character++) { // nothing in it may steer the terminal
            if (*character == '\n') x51AddText(safe, "\n    ");
            else x51AddBytes(safe, (unsigned char)*character < ' ' || *character == 127 ? "?" : character, 1);
        }
        x51AddText(safe, "\n");
        x51FreeText(&text);
    }
}

static int askOnScreen(const char *toolName, const char *input);

static int mayRun(int index, const X51Json *input) {
    char question[128], line[64];
    if (patternsMatch(&forbidden, tools[index].name)) return 0;
    if (!tools[index].changesThings || allowsAll || tools[index].isAlwaysAllowed || patternsMatch(&allowed, tools[index].name)) return 1;
    if (!isInteractive) return 0;
    X51Text shown = { 0 };
    addInput(&shown, input);
    if (isFullScreen) {         // in a box that goes away again
        int choice = askOnScreen(tools[index].name, x51TextOf(&shown));
        x51FreeText(&shown);
        if (choice == 'a') tools[index].isAlwaysAllowed = 1;
        return choice == 'a' || choice == 'y';
    }
    isAskingPermission = 1;         // that is shown whatever else goes to a program
    say(ToneTool, "\n%s wants to run:\n", tools[index].name);
    sayText(ToneDetail, &shown);
    isAskingPermission = 0;
    snprintf(question, sizeof question, "Allow? [y]es / [n]o / [a]lways for %s: ", tools[index].name);
    fputs(question, stderr);        // the answer may go to a file
    fflush(stderr);
    if (!readAnswerLine("", line, sizeof line)) return 0;
    const char *answer = line + strspn(line, " \t");
    cutEnd(line);
    const int isAlways = strcasecmp(answer, "a") == 0 || strcasecmp(answer, "always") == 0;
    if (isAlways) tools[index].isAlwaysAllowed = 1;
    return isAlways || strcasecmp(answer, "y") == 0 || strcasecmp(answer, "yes") == 0;
}

// MARK: - The loop: ask, do what the model wants, tell it what came of that, and ask again

static X51Text lastProblem;     // of the last request, for the JSON

#define RESULT_LINES 8
// The first lines of what a tool said; those of a file in the colours of its language.
static void showResult(const X51Json *input, int isReading, const char *output, int isError) {
    const char *path = isReading && !isError ? x51JsonTextOf(input, "path") : NULL, *name = path ? strrchr(path, '/') : NULL, *ending = strrchr(name ? name : path ? path : "", '.'), *end = output;
    X51Text text = { 0 };
    for (int count = 0; *end && count < RESULT_LINES; count++) { end += strcspn(end, "\n"); end += *end == '\n'; }
    if (ending && isFullScreen) {
        Rows rows = { NULL, 0, NULL, 0 }, code = { NULL, 0, NULL, 0 };
        for (const char *line = output; line < end; line += strcspn(line, "\n") + 1) { const char *start = strchr(line, '|'); if (!start || start - line > 8) { x51ClearText(&text); break; } x51AddBytes(&text, start + 1, strcspn(start + 1, "\n")); x51AddText(&text, "\n"); }
        if (text.length && addCode(&code, text.bytes, ending)) {
            int number = 0;
            for (const char *line = output; line < end; line += strcspn(line, "\n") + 1, number++) {
                Row *row = addRow(&rows);
                addWords(row, number ? "  " : "✓ ", (X51ScreenStyle){ X51_PALETTE(6), 0, 0 });
                addSpan(row, line, strcspn(line, "|") + 1, (X51ScreenStyle){ X51_PALETTE(8), 0, 0 }, 0);
                if (number < code.count) addPart(row, &code.rows[number], 0, code.rows[number].text.length);
            }
            freeRows(&code);
            x51FreeText(&text);
            sayRows(&rows);
            return;
        }
        freeRows(&code);
        x51ClearText(&text);
    }
    if (!isFullScreen) x51AddText(&text, "   ");
    x51AddText(&text, isError ? "✖ " : "✓ ");
    for (const char *place = output; place < end; place++) {
        if (*place == '\n') { if (place + 1 < end) x51AddText(&text, isFullScreen ? "\n  " : "\n   "); }
        else x51AddBytes(&text, ((unsigned char)*place < ' ' && *place != '\t') || *place == 127 ? "?" : place, 1);      // nothing in it may steer the terminal
    }
    x51AddText(&text, "\n");
    sayText(isError ? ToneToolProblem : ToneTool, &text);
    endEntry();
}

// Like [edit_file {"path":"a","old_string":"x"}], with at most 120 bytes of the input.
static void showCall(const Block *call) {
    size_t length = strlen(call->text), kept = length;
    if (length > 120) for (kept = 120; kept && (call->text[kept] & 0xC0) == 0x80;) kept--;
    endEntry();
    say(ToneTool, "[%s %.*s%s]\n", call->name, (int)kept, call->text, kept < length ? "…" : "");
    endEntry();
}

static void callTool(const Block *call, X51Text *output, int *hasFailed) {
    X51Json *input = x51ReadJson(call->text, strlen(call->text));
    const char *path = x51JsonTextOf(input, "path");
    int index = 0, showsChange = 0, wasThere = 0;
    X51Text before = { 0 }, after = { 0 };
    while (index < toolCount && (strcmp(tools[index].name, call->name) != 0 || !isOffered(&tools[index]))) index++;
    if (outputForm == OutputEvents) {
        X51Text event = { 0 };
        x51AddText(&event, "{\"type\":\"tool_call\",\"id\":"); x51AddJsonText(&event, call->identifier);
        x51AddText(&event, ",\"name\":"); x51AddJsonText(&event, call->name);
        x51AddFormat(&event, ",\"input\":%s", call->text);
        if (!isSubAgent) endEvent(&event); else x51FreeText(&event);
    }
    if (!isSubAgent) snprintf(activity, sizeof activity, "Running %.40s", call->name);
    if (!isSubAgent) showCall(call);
    *hasFailed = 1;
    if (index == toolCount) x51AddFormat(output, "invalid input: unknown tool `%s`", call->name);
    else if (!input || input->kind != X51JsonObject) x51AddText(output, "invalid input: it is not a JSON object");
    else if (isPlanning && (tools[index].changesThings || tools[index].call == runTaskTool)) x51AddFormat(output, "permission denied: plan mode is on: `%s` is switched off; describe what you would do instead", call->name);
    else if (!mayRun(index, input)) x51AddFormat(output, isInteractive || patternsMatch(&forbidden, call->name) ? "permission denied: user declined `%s`" : "permission denied: `%s` changes things, and nobody is there to ask; the user can allow it with --yes", call->name);
    else {
        X51Text words = { 0 };
        if (runHooksBefore(call->name, call->text, &words)) x51AddFormat(output, "permission denied: blocked by a PreToolUse hook %s", x51TextOf(&words));
        else {
            showsChange = path && (tools[index].call == writeFileTool || tools[index].call == editFileTool);
            if (showsChange) { int status = readWholeFile(path, &before); wasThere = !status; showsChange = !status || status == ENOENT; }
            *hasFailed = tools[index].serverTool ? callServerTool(tools[index].serverTool - 1, input, output) : tools[index].call(input, output);
            showsChange = showsChange && !*hasFailed && readWholeFile(path, &after) == 0;
            if (!wasInterrupted) runHooksAfter(call->name, call->text, *hasFailed, output);
        }
        x51FreeText(&words);
    }
    if (!wasInterrupted && !isSubAgent) {
        showResult(input, index < toolCount && tools[index].call == readFileTool, x51TextOf(output), *hasFailed);
        if (showsChange) noteChange(path, wasThere ? x51TextOf(&before) : NULL, x51TextOf(&after));
    }
    if (outputForm == OutputEvents && !isSubAgent) {
        X51Text event = { 0 };
        x51AddText(&event, "{\"type\":\"tool_result\",\"id\":"); x51AddJsonText(&event, call->identifier);
        x51AddText(&event, ",\"name\":"); x51AddJsonText(&event, call->name);
        x51AddText(&event, ",\"output\":"); x51AddJsonText(&event, x51TextOf(output));
        x51AddFormat(&event, ",\"is_error\":%s", *hasFailed ? "true" : "false");
        endEvent(&event);
    }
    x51FreeText(&before);
    x51FreeText(&after);
    x51FreeJson(input);
}

static char *instructions;      // the system prompt with what is known of this place
static const char *addedInstructions;       // --append-system-prompt
static char instructionsFolder[X51_LONGEST_PATH];
static const char planningPrompt[] = "\n\nPLAN MODE IS ON. You may only inspect the project: read files, list folders, search. "
    "Every tool that changes something (writing or editing files, shell commands, sub-agents) is switched off and will refuse. "
    "Do not try to work around that. Instead, work out what needs to be done and reply with a concrete, numbered plan: "
    "which files you would change and how, which commands you would run, and what could go wrong. "
    "Finish by telling the user to turn plan mode off (/plan) when they want you to carry it out.";

static int prepareInstructions(X51Text *listing) {      // how many files of the user's are in them
    char *here = instructionsFolder;
    X51Text text = { 0 };
    if (!getcwd(here, sizeof instructionsFolder)) strcpy(here, "unknown");
    x51AddText(&text, systemPrompt);
    x51AddFormat(&text, "\nThe working directory is %s.", here);
    int count = addInstructions(&text, listing);
    if (addedInstructions) x51AddFormat(&text, "\n\n%s", addedInstructions);
    if (isPlanning) x51AddText(&text, planningPrompt);
    free(instructions);
    instructions = copyOf(x51TextOf(&text));
    x51FreeText(&text);
    return count;
}

static int reportProblem(const Answer *answer) {
    if (!answer->problem.length) return 0;
    x51ClearText(&lastProblem);
    x51AddText(&lastProblem, answer->problem.bytes);
    say(ToneProblem, "%sagent: %s\n", answer->hasShown && !isFullScreen ? "\n" : "", answer->problem.bytes);
    return 1;
}

// Puts a summary in place of the conversation. Whether that worked.
static int compact(void) {
    strcpy(activity, "Compacting");
    X51Text transcript = { 0 };
    Answer answer;
    if (!messageCount) return 1;
    x51AddText(&transcript, "Summarize the following transcript.\n\n<transcript>\n");
    for (int index = 0; index < messageCount; index++) for (const Block *block = history[index].blocks; block; block = block->next) {
        const char *who = history[index].isAssistant ? "ASSISTANT" : "USER";
        if (block->kind == BlockText) x51AddFormat(&transcript, "%s: %s\n", who, block->text);
        else if (block->kind == BlockCall) x51AddFormat(&transcript, "%s → tool %s %s\n", who, block->name, block->text);
        else if (block->kind == BlockImage) x51AddFormat(&transcript, "%s: [image %s]\n", who, block->name);
        else {
            size_t length = strlen(block->text), cut = length;
            if (length > 2000) for (cut = 2000; cut && (block->text[cut] & 0xC0) == 0x80;) cut--;
            x51AddFormat(&transcript, "tool %s: %.*s", block->isError ? "error" : "result", (int)cut, block->text);
            if (cut < length) x51AddFormat(&transcript, "…[%u more bytes]", (unsigned)(length - cut));
            x51AddText(&transcript, "\n");
        }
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
    if (!answer.problem.length && !wasInterrupted && !x51TextOf(&summary)[strspn(x51TextOf(&summary), " \t\r\n")]) x51AddText(&answer.problem, "compaction produced an empty summary");
    int isDone = !reportProblem(&answer) && !wasInterrupted;
    if (isDone) {
        X51Text text = { 0 };
        x51AddFormat(&text, "[Context was compacted. Summary of the conversation so far:]\n%s", summary.bytes);
        endEntry();
        say(ToneQuiet, "[context compacted: %u tokens, %d messages were put into a summary]\n", (unsigned)lastInputTokens, messageCount);
        if (outputForm == OutputEvents) { X51Text event = { 0 }; x51AddFormat(&event, "{\"type\":\"compacted\",\"before_tokens\":%u,\"messages_dropped\":%d", (unsigned)lastInputTokens, messageCount); endEvent(&event); }
        forgetFrom(0);
        historyEpoch++;
        addBlock(addMessage(0), BlockText, x51TextOf(&text), NULL, NULL, 0);
        addBlock(addMessage(1), BlockText, "Understood. I will continue from that summary.", NULL, NULL, 0);
        lastInputTokens = 0;
        x51FreeText(&text);
    }
    x51FreeText(&summary);
    freeAnswer(&answer);
    return isDone;
}

// As the other AgentiLoops keep it: the members of every object by their names, of several with one name the last.
static void sortMembers(X51Json *value) {
    X51Json *sorted = NULL;
    for (X51Json *part = value->first, *next; part; part = next) {
        next = part->next;
        sortMembers(part);
        if (value->kind != X51JsonObject) continue;
        X51Json **link = &sorted;
        while (*link && strcmp((*link)->name, part->name) < 0) link = &(*link)->next;
        if (*link && strcmp((*link)->name, part->name) == 0) { X51Json *old = *link; *link = old->next; old->next = NULL; x51FreeJson(old); }
        part->next = *link;
        *link = part;
    }
    if (value->kind == X51JsonObject) value->first = sorted;
}

// Adds what the model said to the conversation. How many calls are in it, -1 if one cannot be read.
static int keepAnswer(Answer *answer) {
    static unsigned answerCount;
    Message message = { 1, NULL };
    int callCount = 0;
    answerCount++;
    for (int index = 0; index < answer->partCount; index++) {
        const Part *part = &answer->parts[index];
        if (part->kind == BlockText && part->text.length) addBlock(&message, BlockText, part->text.bytes, NULL, NULL, 0);
        if (part->kind != BlockCall || !part->name || wasInterrupted) continue;
        const char *text = x51TextOf(&part->text);
        if (!text[strspn(text, " \t\r\n")]) text = "{}";
        X51Json *input = x51ReadJson(text, strlen(text));
        char identifier[48];
        if (!input) {
            x51AddFormat(&answer->problem, strcmp(answer->stopReason, "max_tokens") == 0
                         ? "the answer was too long and broke off within a %s call; ask for smaller steps" : "the model's %s call is not JSON", part->name);
            callCount = -1;
            break;
        }
        X51Text written = { 0 };
        sortMembers(input);
        x51AddJson(&written, input);
        snprintf(identifier, sizeof identifier, "call_%u_%d", answerCount, index);     // for a server that gives none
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

static X51Text lastWords;       // the last answer
static int turnTotal, callTotal;    // of a sub-agent
static int isLogging;               // AGENTILOOP_LOG=debug

// Goes on until the model has nothing more to do. Whether it came to that.
static int runTurns(void) {
    int isDone = 0;
    const char *reason = "other";
    char stopReason[32];
    x51ClearText(&lastProblem);
    x51ClearText(&lastWords);
    for (int turn = 0;; turn++) {
        Answer answer;
        if (turn == turnLimit) { x51AddFormat(&lastProblem, "max_turns (%d) reached", turnLimit); say(ToneProblem, "agent: stopped after %d turns; say \"go on\" to continue\n", turnLimit); break; }
        uint32_t begun = x51Milliseconds();
        askModel(instructions, 1, service.outputTokens, !isSubAgent, &answer);
        turnTotal++;
        if (answer.inputTokens) lastInputTokens = answer.inputTokens;
        if (outputForm == OutputEvents && !isSubAgent && !answer.problem.length) { X51Text event = { 0 }; x51AddFormat(&event, "{\"type\":\"turn\",\"input_tokens\":%u,\"output_tokens\":%u,\"elapsed_ms\":%u,\"first_token_ms\":", answer.inputTokens, answer.outputTokens, (unsigned)(x51Milliseconds() - begun)); if (answer.hasShown) x51AddFormat(&event, "%u", (unsigned)answer.firstAfter); else x51AddText(&event, "null"); endEvent(&event); }
        if (isLogging && !isFullScreen && !answer.problem.length) fprintf(stderr, "DEBUG turn input_tokens=%u output_tokens=%u elapsed_ms=%u stop_reason=%s\n", answer.inputTokens, answer.outputTokens, (unsigned)(x51Milliseconds() - begun), answer.stopReason);
        if (!isSubAgent && !answer.problem.length && !wasInterrupted) noteSpeed(&answer, x51Milliseconds() - begun);
        if (strcmp(answer.stopReason, "refusal") == 0) {
            // Left in the conversation it would be sent again, and refused again, each time.
            x51AddText(&lastProblem, "The model refused this request. The conversation was reset: rephrase it, or start a new task.");
            say(ToneProblem, "agent: %s\n", lastProblem.bytes);
            forgetFrom(0);
            lastInputTokens = 0;
            historyEpoch++;
            if (!isSubAgent) beginSession();
            freeAnswer(&answer);
            reason = "refusal";
            break;
        }
        int callCount = answer.problem.length && !answer.hasShown ? 0 : keepAnswer(&answer);
        if (answer.hasShown && !isSubAgent && outputForm == OutputText) { say(ToneAnswer, "\n"); endEntry(); }
        if (!isSubAgent && !isFullScreen && getenv("AGENTILOOP_SPEED") && speed[0]) say(ToneQuiet, "   %s\n", speed);
        int hasWords = 0;
        for (int index = 0; index < answer.partCount; index++) hasWords |= answer.parts[index].kind == BlockText && answer.parts[index].text.length;
        if (hasWords || !isSubAgent) x51ClearText(&lastWords);        // what a sub-agent said last counts, even if it was not at the very end
        for (int index = 0; index < answer.partCount; index++) if (answer.parts[index].kind == BlockText) x51AddText(&lastWords, x51TextOf(&answer.parts[index].text));
        if (outputForm == OutputEvents && !isSubAgent && lastWords.length) { X51Text event = { 0 }; x51AddText(&event, "{\"type\":\"text\",\"text\":"); x51AddJsonText(&event, lastWords.bytes); endEvent(&event); }
        int hasFailed = reportProblem(&answer), hasNothing = !answer.partCount;
        strlcpy(stopReason, answer.stopReason[0] ? answer.stopReason : "other", sizeof stopReason);
        freeAnswer(&answer);
        if (hasFailed || wasInterrupted) break;
        if (callCount <= 0) { isDone = 1; reason = stopReason; if (hasNothing) say(ToneQuiet, "(the model said nothing)\n"); break; }
        const Message *asked = &history[messageCount - 1];
        const Block *call = asked->blocks;
        const int place = messageCount;
        for (addMessage(0); call && !wasInterrupted; call = call->next) {
            X51Text output = { 0 };
            int isError;
            if (call->kind != BlockCall) continue;
            callTool(call, &output, &isError);
            callTotal++;
            if (!wasInterrupted) addBlock(&history[place], BlockResult, x51TextOf(&output), call->identifier, NULL, isError);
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
    if (!isSubAgent && (isDone || strcmp(reason, "refusal") == 0)) {
        if (outputForm == OutputEvents) { X51Text event = { 0 }; x51AddFormat(&event, "{\"type\":\"done\",\"stop_reason\":\"%s\"", reason); endEvent(&event); }
        runHooksAtEnd(reason);
    }
    return isDone;
}

static void keepSession(void) {
    X51Text problem = { 0 };
    strlcpy(session.provider, providerName, sizeof session.provider);
    strlcpy(session.model, service.model, sizeof session.model);
    saveSession(&problem);
    if (problem.length) x51AddText(&problem, "\n");
    sayText(ToneProblem, &problem);
}

// Whether it was done.
static int runRequest(const char *words) {
    char here[X51_LONGEST_PATH];
    X51Text shown = { 0 };
    wasInterrupted = 0;
    learnLimits();
    if (!service.model[0]) { x51ClearText(&lastProblem); x51AddFormat(&lastProblem, "%s gives no list of models; name one with -m", service.address); say(ToneProblem, "agent: %s\n", lastProblem.bytes); return 0; }
    if (lastInputTokens >= (uint32_t)service.compactsAt && !compact()) return 0;
    int before = messageCount;
    beginUndo(historyEpoch, before, words);
    addMentions(addMessage(0), words, &shown);
    sayText(ToneQuiet, &shown);
    int isDone = runTurns();
    // A request that got no answer at all is not sent again with the next one.
    if (!isDone && messageCount == before + 1 && !wasInterrupted) forgetFrom(before);
    if (wasInterrupted) say(ToneQuiet, "[interrupted]\n");
    keepSession();
    if (getcwd(here, sizeof here) && strcmp(here, instructionsFolder) != 0) { prepareInstructions(NULL); say(ToneQuiet, "working directory: %s\n", here); }
    return isDone;
}

// A conversation of its own for one task; only its last answer comes back.
static int runTaskTool(const X51Json *input, X51Text *output) {
    const char *prompt = x51JsonTextOf(input, "prompt");
    char here[X51_LONGEST_PATH];
    if (!prompt || !prompt[strspn(prompt, " \t\r\n")]) { x51AddText(output, "invalid input: prompt is empty"); return 1; }
    Message *kept = history;
    const int keptCount = messageCount, keptCapacity = messageCapacity;
    const uint32_t keptTokens = lastInputTokens, beganInput = totalInput, beganOutput = totalOutput;
    const unsigned keptEpoch = historyEpoch;
    if (!getcwd(here, sizeof here)) here[0] = 0;
    history = NULL;
    messageCount = messageCapacity = turnTotal = callTotal = 0;
    lastInputTokens = 0;
    isSubAgent = 1;
    addBlock(addMessage(0), BlockText, prompt, NULL, NULL, 0);
    int isDone = runTurns();
    isSubAgent = 0;
    forgetFrom(0);
    free(history);
    history = kept;
    messageCount = keptCount;
    messageCapacity = keptCapacity;
    lastInputTokens = keptTokens;
    historyEpoch = keptEpoch;       // what is above can still be rewound
    if (here[0]) chdir(here);
    if (!isDone) { x51AddFormat(output, "sub-agent failed: %s", wasInterrupted ? "interrupted" : x51TextOf(&lastProblem)); return 1; }
    if (lastWords.length) cutEnd(lastWords.bytes);
    const char *said = x51TextOf(&lastWords) + strspn(x51TextOf(&lastWords), " \t\r\n");
    x51AddFormat(output, "%s\n\n[sub-agent: %d turn(s), %d tool call(s), %u input + %u output tokens]", *said ? said : "(the sub-agent gave no final answer)", turnTotal, callTotal, (unsigned)(totalInput - beganInput), (unsigned)(totalOutput - beganOutput));
    return 0;
}

// MARK: - Setting it up

static int readSecret(const char *question, char *line, int capacity) {
    if (isFullScreen) return askInBox(question, line, capacity, 1);
    struct X51TerminalSettings settings;
    int isTerminal = x51GetTerminalSettings(0, &settings) == 0;
    uint32_t flags = settings.flags;
    if (isTerminal) { settings.flags &= ~(uint32_t)X51_TERMINAL_ECHO; x51SetTerminalSettings(0, &settings); }
    int isRead = readAnswerLine(question, line, capacity);
    if (isTerminal) { settings.flags = flags; x51SetTerminalSettings(0, &settings); putchar('\n'); }
    return isRead;
}

static int saysYes(const char *question) {      // which is also what no answer means
    char line[16];
    if (!readAnswerLine(question, line, sizeof line)) return 0;
    cutEnd(line);
    const char *answer = line + strspn(line, " \t");
    return !*answer || strcasecmp(answer, "y") == 0 || strcasecmp(answer, "yes") == 0;
}

// Asks, tries whether it works, and only then keeps it. Whether that was not to be.
static int setUp(void) {
    static const char *const names[] = { "", "openai", "anthropic", "openai", "omlx", "codex" };
    static const char *const keyNames[] = { "", "OPENAI_API_KEY", "ANTHROPIC_API_KEY", "OPENAI_API_KEY", "OMLX_API_KEY", "" };     // Codex keeps its own tokens
    char choice[16], address[400], key[1024], model[256], path[X51_LONGEST_PATH], question[600], omlxKey[256];
    int status = x51ControlNetwork(X51NetworkWait, 10000), port;
    if (status < 0) { say(ToneProblem, "agent: %s\n", strerror(-status)); return 1; }
    say(ToneQuiet, "Welcome to AgentiLoop! Let's set things up (about a minute).\nSettings are kept in %s. `agent --setup` or /setup does this again, `agent --reset` removes them.\n", agentPath("", path));
    for (;;) {
        say(ToneQuiet, "\nWhere does the language model run?\n  1  Ollama, LM Studio or another server with OpenAI's interface (on this Mac: 10.0.51.1)\n  2  Claude (Anthropic), with an API key from console.anthropic.com or a Claude Code token\n  3  OpenAI, with an API key from platform.openai.com\n  4  oMLX on this Mac\n"
            "  5  Codex: your ChatGPT Plus/Pro plan (sign in first with `codex login`, and copy its auth.json to ~/.codex here)\n");
        if (!readAnswerLine("Choice [1]: ", choice, sizeof choice)) return 1;
        int kind = choice[0] ? choice[0] - '0' : 1, isLocal = kind == 1 || kind == 4;
        if (kind < 1 || kind > 5 || choice[1]) { say(ToneProblem, "Please enter a number from 1 to 5.\n"); continue; }
        address[0] = key[0] = 0;
        // What oMLX says about itself needs no questions.
        if (isLocal && (kind == 1 || !readOmlxSettings(&port, omlxKey, sizeof omlxKey))) {
            const char *usual = kind == 4 ? "http://10.0.51.1:8000/v1" : "http://10.0.51.1:11434/v1";
            snprintf(question, sizeof question, "Address [%s]: ", usual);
            if (!readAnswerLine(question, address, sizeof address)) return 1;
            if (!address[0]) strlcpy(address, usual, sizeof address);
        }
        if (kind != 5 && (!isLocal || address[0]) && !readSecret(isLocal ? "Key, if it wants one (it does not show): " : kind == 2 ? "Key: an API key (sk-ant-api…) or a Claude Code token (sk-ant-oat01…, from `claude setup-token`); it does not show: " : "Key (it does not show): ", key, sizeof key)) return 1;
        if (!key[0] && !isLocal && kind != 5) { say(ToneProblem, "The key is empty.\n"); continue; }
        if (key[0]) setenv(keyNames[kind], key, 1); else if (*keyNames[kind]) unsetenv(keyNames[kind]);
        if (address[0]) setenv(kind == 4 ? "OMLX_BASE_URL" : "OPENAI_BASE_URL", address, 1); else if (kind == 3) unsetenv("OPENAI_BASE_URL");
        int isReady = chooseService(NULL, NULL, names[kind]);
        say(ToneQuiet, "Checking the connection...\n");
        if (!isReady || !readModels()) {
            say(ToneProblem, "Connection failed.\n  %s\n", serverProblem);
            if (*keyNames[kind]) unsetenv(keyNames[kind]);
            if (saysYes("Try again? [Y/n] ")) continue;
            say(ToneQuiet, "Nothing was saved.\n");
            return 1;
        }
        int isKnown = 0, shownCount = modelCount < 15 ? modelCount : 15;
        for (int index = 0; index < modelCount; index++) isKnown |= strcmp(models[index].name, service.model) == 0;
        say(ToneQuiet, "Connected (%d models).\n", modelCount);
        if (!isKnown && modelCount) strlcpy(service.model, models[0].name, sizeof service.model);
        for (int index = 0; index < shownCount; index++) say(ToneQuiet, "  %2d  %s%s\n", index + 1, models[index].name, strcmp(models[index].name, service.model) == 0 ? "  (the usual one)" : "");
        if (modelCount > shownCount) say(ToneQuiet, "      and %d more: type the name\n", modelCount - shownCount);
        model[0] = 0;
        if (!modelCount && service.model[0]) say(ToneQuiet, "The server lists no models; using %s. /model changes it later.\n", service.model);
        for (int isChosen = !modelCount && service.model[0]; !isChosen;) {
            snprintf(question, sizeof question, "Model [%s]: ", service.model);
            if (!readAnswerLine(question, model, sizeof model)) return 1;
            int number = model[strspn(model, "0123456789")] ? 0 : atoi(model);
            isChosen = !model[0];
            if (number >= 1 && number <= shownCount) strlcpy(model, models[number - 1].name, sizeof model);
            for (int index = 0; index < modelCount && !isChosen; index++) isChosen = strcmp(models[index].name, model) == 0;
            snprintf(question, sizeof question, "`%s` is not in the list; use it anyway? [y/N] ", model);
            if (!isChosen) { if (!readAnswerLine(question, choice, sizeof choice)) return 1; isChosen = tolower((unsigned char)choice[0]) == 'y'; }
        }
        if (model[0]) strlcpy(service.model, model, sizeof service.model);
        mkdir(agentPath("", path), 0700);
        agentPath("env", path);
        X51Text text = { 0 };
        x51AddText(&text, "# Written by `agent --setup`. Delete with `agent --reset`.\n");
        if (key[0]) x51AddFormat(&text, "%s=%s\n", keyNames[kind], key);
        if (address[0]) x51AddFormat(&text, "%s=%s\n", kind == 4 ? "OMLX_BASE_URL" : "OPENAI_BASE_URL", address);
        unlink(path);
        int file = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        int isKept = file >= 0 && write(file, x51TextOf(&text), text.length) == (ssize_t)text.length;
        if (file >= 0) close(file);
        x51FreeText(&text);
        memset(key, 0, sizeof key);
        if (!isKept) { say(ToneProblem, "%s: %s\n", path, strerror(errno)); return 1; }
        // What was set for another kind of server would be used before this one.
        for (int other = 1; other <= 4; other++) if (strcmp(keyNames[other], keyNames[kind]) != 0) unsetenv(keyNames[other]);
        if (kind != 1) unsetenv("OPENAI_BASE_URL");
        time_t now = time(NULL);
        strftime(setUpAt, sizeof setUpAt, "%Y-%m-%dT%H:%M:%SZ", gmtime(&now));
        strlcpy(last.provider, providerName, sizeof last.provider);
        keepSettings();
        say(ToneQuiet, "Kept in %s, which only you can read.\nAll set: %s / %s.\n", path, providerName, service.model);
        return 0;
    }
}

static void removeAll(const char *path) {       // a folder with everything in it; links are removed, not followed
    char inside[X51_LONGEST_PATH];
    for (int hasMore = 1; hasMore;) {           // from the start again, as removing changes what is read
        DIR *folder = opendir(path);
        struct dirent *entry;
        hasMore = 0;
        while (folder && (entry = readdir(folder))) {
            if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0 || (size_t)snprintf(inside, sizeof inside, "%s/%s", path, entry->d_name) >= sizeof inside) continue;
            if (entry->d_type == X51KindDirectory) removeAll(inside); else unlink(inside);
            struct X51FileInformation information;
            hasMore |= x51FileInformation(inside, &information, 0) < 0;
        }
        if (folder) closedir(folder);
    }
    rmdir(path);
}

static int resetAll(void) {
    char path[X51_LONGEST_PATH], full[X51_LONGEST_PATH], home[X51_LONGEST_PATH], line[16];
    struct X51FileInformation information;
    makeAbsolute(agentPath("", path), full);
    makeAbsolute("~", home);
    if (x51FileInformation(full, &information, 0) < 0) { printf("Nothing to reset: there is no %s.\n", full); return 0; }
    // AGENTILOOP_HOME could be anything.
    if (information.kind != X51KindDirectory || strcmp(full, "/") == 0 || strncmp(home, full, strlen(full)) == 0) { fprintf(stderr, "agent: %s is not a folder of the agent's own\n", full); return 1; }
    printf("This deletes %s with all that is in it: the key, the settings, what you typed, all sessions, and also your own mcp.json, hooks.json, commands and notes there.\n", full);
    if (!allowsAll && (!readAnswerLine("Type `reset` to go on: ", line, sizeof line) || strcmp(line, "reset") != 0)) { puts("Cancelled; nothing changed."); return 0; }
    removeAll(full);
    if (x51FileInformation(full, &information, 0) == 0) { fprintf(stderr, "agent: not all of %s could be deleted\n", full); return 1; }
    puts("The agent is as new.");
    return 0;
}

// MARK: - What can be typed

static void useModel(const char *name) {
    strlcpy(service.model, name, sizeof service.model);
    service.outputTokens = 0;
    keepSettings();
    keepSession();          // it goes on with this one another time
    say(ToneQuiet, "Using %s.\n", service.model);
}

// The list, or a model of it by its number.
static void showModels(const char *which) {
    static const char *const known[][2] = {     // for when Anthropic cannot be reached
        { "claude-fable-5-2", "Claude Fable 5.2" }, { "claude-fable-5-1", "Claude Fable 5.1" }, { "claude-opus-5", "Claude Opus 5" }, { "claude-sonnet-5", "Claude Sonnet 5" }, { "claude-fable-5", "Claude Fable 5" }, { "claude-opus-4-8", "Claude Opus 4.8" },
        { "claude-opus-4-7", "Claude Opus 4.7" }, { "claude-sonnet-4-6", "Claude Sonnet 4.6" }, { "claude-opus-4-6", "Claude Opus 4.6" }, { "claude-opus-4-5-20251101", "Claude Opus 4.5" }, { "claude-haiku-4-5-20251001", "Claude Haiku 4.5" }, { "claude-sonnet-4-5-20250929", "Claude Sonnet 4.5" }
    };
    char line[256], question[400];
    int isNumber = *which && !which[strspn(which, "0123456789")];
    if (*which && !isNumber) { useModel(which); return; }
    int isGood = readModels();
    if (service.isAnthropic && !modelCount) for (size_t index = 0; index < sizeof known / sizeof known[0]; index++) addModel(known[index][0], known[index][1]);
    if (!modelCount) { say(ToneProblem, "%s%s\n", isGood ? "the server gives no list of models" : "could not list models: ", isGood ? "" : serverProblem); if (isNumber) return; }
    if (!isNumber) {
        for (int index = 0; index < modelCount; index++) {
            const Model *model = &models[index];
            say(ToneQuiet, "%s %2d. %-28s %s  %s\n", strcmp(model->name, service.model) == 0 ? "*" : " ", index + 1, model->name, strcmp(model->title, model->name) == 0 ? "" : model->title, model->date);
        }
        if (isFullScreen) { say(ToneQuiet, "current: %s; /model <number or name> uses another\n", service.model); return; }
        snprintf(question, sizeof question, "select [1-%d] or type a model id (enter to keep %s): ", modelCount, service.model);
        if (!readAnswerLine(question, line, sizeof line)) return;
        which = line + strspn(line, " \t");
        if (!*which) return;
        if (which[strspn(which, "0123456789")]) { useModel(which); return; }
    }
    int number = atoi(which);
    if (number < 1 || number > modelCount) say(ToneQuiet, "out of range [1-%d]\n", modelCount);
    else { snprintf(line, sizeof line, "%s", models[number - 1].name); useModel(line); }
}

// What the user ran is part of the conversation too.
static void runOwnCommand(const char *command) {
    X51Text output = { 0 }, note = { 0 };
    wasInterrupted = 0;
    command += strspn(command, " \t");
    if (isFullScreen) say(ToneQuiet, "$ %s\n", command);
    runCommand(command, 3600, &output, 1);
    if (output.length) { cutEnd(output.bytes); output.length = strlen(output.bytes); }
    if (!output.length) say(ToneQuiet, "(no output)\n");
    x51AddFormat(&note, "I ran this shell command myself in the project folder:\n$ %s\n\n%s", command, output.length ? output.bytes : "(no output)");
    addBlock(addMessage(0), BlockText, x51TextOf(&note), NULL, NULL, 0);
    x51FreeText(&output);
    x51FreeText(&note);
    keepSession();
}

static void clearTranscript(void);

// MARK: What was said before, also another time (history.txt, as the other AgentiLoops have it)

static char **said;
static int saidCount, saidPlace;

static void addSaid(char *words) {
    said = mustHave(realloc(said, (size_t)(saidCount + 1) * sizeof *said));
    said[saidCount++] = words;
    saidPlace = saidCount;
}

static void loadSaid(void) {
    char path[X51_LONGEST_PATH];
    X51Text text = { 0 };
    if (saidCount || readWholeFile(agentPath("history.txt", path), &text)) { x51FreeText(&text); return; }
    const char *line = x51TextOf(&text);
    if (strncmp(line, "#V2\n", 4) == 0) line += 4;
    while (*line) {
        X51Text words = { 0 };
        for (; *line && *line != '\n'; line++) {
            if (*line == '\\' && (line[1] == 'n' || line[1] == '\\')) { line++; x51AddText(&words, *line == 'n' ? "\n" : "\\"); } else x51AddBytes(&words, line, 1);
        }
        line += *line == '\n';
        if (words.length) addSaid(copyOf(words.bytes));
        x51FreeText(&words);
    }
    x51FreeText(&text);
}

static void keepSaid(const char *words) {
    char path[X51_LONGEST_PATH];
    X51Text text = { 0 };
    saidPlace = saidCount;
    if (saidCount && strcmp(said[saidCount - 1], words) == 0) return;
    addSaid(copyOf(words));
    x51AddText(&text, "#V2\n");
    for (int index = saidCount > MOST_SAID ? saidCount - MOST_SAID : 0; index < saidCount; index++) {
        for (const char *place = said[index]; *place; place++) { if (*place == '\\') x51AddText(&text, "\\\\"); else if (*place == '\n') x51AddText(&text, "\\n"); else x51AddBytes(&text, place, 1); }
        x51AddText(&text, "\n");
    }
    mkdir(agentPath("", path), 0700);
    writeWholeFile(agentPath("history.txt", path), x51TextOf(&text), text.length);
    x51FreeText(&text);
}

static int hasWithin(const char *text, const char *wanted) {    // in capitals or not
    size_t length = strlen(wanted);
    for (; *text; text++) if (strncasecmp(text, wanted, length) == 0) return 1;
    return !length;
}

static void showSaid(const char *wanted) {
    int count = 0, skipped;
    for (int index = 0; index < saidCount; index++) count += strncmp(said[index], "/history", 8) != 0 && hasWithin(said[index], wanted);
    if (!count) { say(ToneQuiet, *wanted ? "no saved prompt contains \"%s\"\n" : "no saved prompts yet\n", wanted); return; }
    X51Text about = { 0 };
    if (count > 20) x51AddFormat(&about, "last 20 of %d", count); else x51AddFormat(&about, "%d", count);
    x51AddText(&about, " saved prompt(s)");
    if (*wanted) x51AddFormat(&about, " containing \"%s\"", wanted);
    x51AddText(&about, isFullScreen ? ", oldest first (Up recalls them):\n" : ", oldest first:\n");
    sayText(ToneQuiet, &about);
    skipped = count - 20;
    for (int index = 0; index < saidCount; index++) {
        if (strncmp(said[index], "/history", 8) == 0 || !hasWithin(said[index], wanted) || skipped-- > 0) continue;
        int length = firstLineOf(said[index], 100);
        say(ToneQuiet, "  %.*s%s\n", length, said[index], said[index][length] ? "…" : "");
    }
}

// MARK: Commands

// The conversation as it is now, after another one was taken up or some of it was undone.
static void replay(void) {
    for (int index = 0; index < messageCount; index++) for (const Block *block = history[index].blocks; block; block = block->next) {
        if (block->kind == BlockText && !block->text[strspn(block->text, " \t\r\n")]) continue;
        endEntry();
        if (block->kind == BlockText) {
            if (!isFullScreen && !history[index].isAssistant) say(ToneUser, "\n> ");
            sayBytes(history[index].isAssistant ? ToneAnswer : ToneUser, block->text, strlen(block->text));
            say(history[index].isAssistant ? ToneAnswer : ToneUser, "\n");
        } else if (block->kind == BlockCall) showCall(block);
        else if (block->kind == BlockResult) {
            const Block *call = index ? history[index - 1].blocks : NULL;
            while (call && (call->kind != BlockCall || strcmp(call->identifier, block->identifier) != 0)) call = call->next;
            X51Json *input = call ? x51ReadJson(call->text, strlen(call->text)) : NULL;
            showResult(input, call && strcmp(call->name, "read_file") == 0, block->text, block->isError);
            x51FreeJson(input);
        }
    }
    endEntry();
    if (messageCount && !isFullScreen) say(ToneQuiet, "\n── end of previous conversation ──\n");
}

static void clearAll(void) {
    forgetFrom(0);
    historyEpoch++;
    lastInputTokens = 0;
    clearUndo();
    x51ClearText(&todos);
    beginSession();
    prepareInstructions(NULL);
    clearTranscript();
}

// Back to before a request, numbered from 0. Its words, which the caller frees.
static char *goBackTo(int number, const char *doing) {
    UndoPrompt prompt = undoPromptAt(historyEpoch, number);
    char *words = copyOf(prompt.text);
    int count = messageCount - prompt.index;
    X51Text output = { 0 };
    rewindTo(historyEpoch, number, &output);
    if (count < 0) count = 0;
    forgetFrom(prompt.index);
    lastInputTokens = 0;
    keepSession();
    clearTranscript();
    if (isFullScreen) replay();
    x51AddFormat(&output, "%s %d \"%.*s\": %d message(s) dropped (shell commands are not undone)\n", doing, number + 1, firstLineOf(words, 60), words, count);
    sayText(ToneQuiet, &output);
    return words;
}

static void showPrompts(void) {
    int count = countUndoPrompts(historyEpoch);
    if (!count) { say(ToneQuiet, "nothing to rewind (prompts sent since the session was opened, cleared or compacted can be rewound)\n"); return; }
    say(ToneQuiet, "/rewind <n> goes back to before prompt n: its file changes and everything after it are undone\n");
    for (int index = 0; index < count; index++) {
        UndoPrompt prompt = undoPromptAt(historyEpoch, index);
        say(ToneQuiet, "%3d. %.*s", index + 1, firstLineOf(prompt.text, 60), prompt.text);
        if (prompt.files) say(ToneQuiet, "  (%d file%s changed)", prompt.files, prompt.files == 1 ? "" : "s");
        say(ToneQuiet, "\n");
    }
}

static void showContext(void) {
    unsigned sizes[4] = { 0 }, toolBytes = 0, offered = 0, callCount = 0, resultCount = 0, imageCount = 0;
    for (int index = 0; index < toolCount; index++) if (isOffered(&tools[index])) { offered++; toolBytes += (unsigned)(strlen(tools[index].name) + strlen(tools[index].description) + strlen(tools[index].schema)); }
    for (int index = 0; index < messageCount; index++) for (const Block *block = history[index].blocks; block; block = block->next) {
        unsigned length = (unsigned)strlen(block->text);
        if (block->kind == BlockText) sizes[history[index].isAssistant] += length;
        else if (block->kind == BlockCall) { sizes[2] += length + (unsigned)strlen(block->name); callCount++; }
        else if (block->kind == BlockResult) { sizes[3] += length; resultCount++; }
        else imageCount++;
    }
    unsigned system = (unsigned)strlen(instructions), total = (system + toolBytes + sizes[0] + sizes[1] + sizes[2] + sizes[3] + 3) / 4;
    say(ToneQuiet, "context estimate (about 4 bytes of text per token):\n  system prompt      ~%u tokens\n  tools (%u)         ~%u tokens\n  your messages      ~%u tokens\n  replies            ~%u tokens\n  tool calls (%u)     ~%u tokens\n  tool results (%u)   ~%u tokens\n",
        (system + 3) / 4, offered, (toolBytes + 3) / 4, (sizes[0] + 3) / 4, (sizes[1] + 3) / 4, callCount, (sizes[2] + 3) / 4, resultCount, (sizes[3] + 3) / 4);
    if (imageCount) say(ToneQuiet, "  images             %u (not counted)\n", imageCount);
    say(ToneQuiet, "  total              ~%u tokens", total);
    if (service.windowTokens) say(ToneQuiet, " (%u%% of %d)", total * 100 / (unsigned)service.windowTokens, service.windowTokens);
    say(ToneQuiet, "\n");
    if (lastInputTokens) say(ToneQuiet, "last request: %u input tokens as counted by the server\n", (unsigned)lastInputTokens);
}

static void showUsage(void) {
    say(ToneQuiet, "%u request(s) since start: %u input + %u output = %u tokens", (unsigned)requestCount, (unsigned)totalInput, (unsigned)totalOutput, (unsigned)(totalInput + totalOutput));
    if (totalCacheRead || totalCacheWritten) say(ToneQuiet, " (prompt cache: %u read, %u written)", (unsigned)totalCacheRead, (unsigned)totalCacheWritten);
    say(ToneQuiet, "\n");
}

static void showStatus(void) {
    char here[X51_LONGEST_PATH];
    X51Text files = { 0 }, names = { 0 };
    addInstructions(NULL, &files);
    for (int index = 0; index < toolCount; index++) if (isOffered(&tools[index])) x51AddFormat(&names, "%s%s", names.length ? ", " : "", tools[index].name);
    int offered = 0;
    for (int index = 0; index < toolCount; index++) offered += isOffered(&tools[index]);
    say(ToneQuiet, "folder:        %s\nprovider:      %s at %s\nmodel:         %s", getcwd(here, sizeof here) ? here : "?", providerName, service.address, service.model);
    if (!service.outputTokens) say(ToneQuiet, "  (limits are looked up on the first request)\n");
    else {
        say(ToneQuiet, "  (max output %d tokens", service.outputTokens);
        if (service.windowTokens) say(ToneQuiet, ", context %d", service.windowTokens);
        if (service.compactsAt == 0x7FFFFFFF) say(ToneQuiet, ", compaction off)\n"); else say(ToneQuiet, ", compact at %d)\n", service.compactsAt);
    }
    say(ToneQuiet, "session:       %s  (%d messages", session.identifier, messageCount);
    if (lastInputTokens) say(ToneQuiet, ", last request %u input tokens", (unsigned)lastInputTokens);
    say(ToneQuiet, ")\nplan mode:     %s\ntools:         %d: ", isPlanning ? "on (/plan off to run tools again)" : "off", offered);
    if (countServers()) x51AddFormat(&names, "  (%d of them from %d MCP server(s))", countServerTools(), countServers());
    x51AddText(&names, "\n");
    sayText(ToneQuiet, &names);
    if (countHooks()) say(ToneQuiet, "hooks:         %d (/hooks lists them)\n", countHooks()); else say(ToneQuiet, "hooks:         none\n");
    say(ToneQuiet, files.length ? "instructions:\n" : "instructions:  none (/init creates AGENTS.md)\n");
    sayText(ToneQuiet, &files);
    say(ToneQuiet, "settings:      max turns %d, retries %d\nusage:         ", turnLimit, retryLimit);
    showUsage();
}

static void copyReply(const char *which) {
    X51Text text = { 0 };
    int number = *which ? atoi(which) : 1;
    const char *words = number > 0 ? replyFromEnd(number, &text) : NULL;
    if (number < 1) say(ToneQuiet, "usage: /copy [n]  (1 = the last reply, 2 = the one before, ...)\n");
    else if (!words) say(ToneQuiet, number == 1 ? "no reply to copy yet\n" : "there is no reply #%d from the end\n", number);
    else if (copyToClipboard(words, (int)strlen(words)) < 0) say(ToneProblem, "it could not be copied\n");
    else {
        int letters = 0;
        for (const char *place = words; *place; letters++) x51ReadLetter(&place);
        if (number == 1) say(ToneQuiet, "copied the last reply (%d characters) to the clipboard\n", letters); else say(ToneQuiet, "copied reply #%d from the end (%d characters) to the clipboard\n", number, letters);
    }
    x51FreeText(&text);
}

static void setUpAgain(void) {
    const Service kept = service;
    const char *keptProvider = providerName;
    const int wasGuest = isGuest;
    int hasFailed = setUp();
    if (hasFailed) { service = kept; providerName = keptProvider; isGuest = wasGuest; }
    wasInterrupted = 0;
    say(ToneQuiet, hasFailed ? "setup cancelled; nothing was saved\n" : "Using %s at %s.\n", service.model, service.address);
}

static const char helpText[] =
    "/model [n|name] lists the models, or uses another\n/usage          tokens so far\n/context        what fills the context\n/status         folder, model, session, tools, hooks\n"
    "/clear          starts a new conversation\n/compact        puts a summary in place of this one\n/sessions       lists the saved ones\n/resume <n|id>  goes on with a saved one\n/export [file]  saves this one as Markdown\n/copy [n]       copies the last reply, or the nth from the end\n/history [text] searches what you said before\n"
    "/undo           takes back the file changes of the last prompt\n/retry          undoes the last prompt and sends it again\n/rewind [n]     lists your prompts, or goes back to before one\n/diff           what has changed in the git repository, or else what the tools changed\n"
    "/plan [on|off]  plan mode: nothing is changed, the model plans\n/todos          the model's checklist\n/cd [dir]       shows or changes the working directory\n/init           makes an AGENTS.md\n/memory         reads AGENTS.md or CLAUDE.md again\n"
    "/commands       lists your own commands\n/hooks          lists the hooks\n/mcp            lists the MCP servers\n/setup          chooses the server, key and model again\n/quit           ends\n"
    "!COMMAND        runs a command yourself; the model sees what came of it\n# NOTE          adds a note to AGENTS.md\n@FILE           in a request: the file, folder or picture goes with it\n";

// What was typed: a command of the agent's or the shell's, or a request. Whether that was the end.
static int followWords(char *line) {
    X51Text output = { 0 };
    char *words = line, *own = NULL, *again = NULL;
    size_t length = strcspn(line, " \t\n");
    int fromServer = askServerPrompt(line, &output), isEnd = 0;
    wasInterrupted = 0;
    if (fromServer < 0) { x51AddText(&output, "\n"); sayText(ToneProblem, &output); return 0; }
    if (fromServer) words = output.bytes;
    else if ((own = ownCommand(line))) words = own;
    if (words != line) { runRequest(words); free(own); x51FreeText(&output); return 0; }
    if (*line == '!') { if (line[1 + strspn(line + 1, " ")]) runOwnCommand(line + 1); return 0; }
    if (*line == '#' && line[1] == ' ' && line[strspn(line, "# \t")]) { rememberNote(line + 2 + strspn(line + 2, " \t"), &output); sayText(ToneQuiet, &output); prepareInstructions(NULL); return 0; }
    if (*line != '/' || memchr(line + 1, '/', length - 1)) { runRequest(line); return 0; }      // a path is no command
    char *rest = line + length + strspn(line + length, " \t\n");
    for (size_t end = strlen(rest); end && strchr(" \t\n", rest[end - 1]);) rest[--end] = 0;
    line[length] = 0;
    #define IS(name) (strcmp(line, name) == 0)
    if (IS("/quit") || IS("/exit")) isEnd = 1;
    else if (IS("/clear")) { clearAll(); say(ToneQuiet, "context and tool history cleared; new session %s\n", session.identifier); }
    else if (IS("/compact")) { if (!messageCount) say(ToneQuiet, "nothing to compact\n"); else if (learnLimits(), compact()) keepSession(); }
    else if (IS("/models") || IS("/model")) showModels(rest);
    else if (IS("/usage")) {
        showUsage();
        if (lastInputTokens && service.windowTokens) say(ToneQuiet, "context: %u of %d tokens (%u%%)\n", (unsigned)lastInputTokens, service.windowTokens, (unsigned)((uint64_t)lastInputTokens * 100 / (unsigned)service.windowTokens));
        else if (lastInputTokens) say(ToneQuiet, "context: %u tokens\n", (unsigned)lastInputTokens);
    }
    else if (IS("/context")) showContext();
    else if (IS("/status")) showStatus();
    else if (IS("/sessions")) listSessions(&output);
    else if (IS("/resume")) {
        if (!*rest) x51AddText(&output, "usage: /resume <n|id>  (see /sessions)\n");
        else if (resumeSession(rest, &output)) {
            if (session.model[0]) strlcpy(service.model, session.model, sizeof service.model);
            service.outputTokens = 0;
            lastInputTokens = 0;
            clearUndo();
            clearTranscript();
            replay();
        }
    }
    else if (IS("/export")) exportConversation(rest, &output);
    else if (IS("/copy")) copyReply(rest);
    else if (IS("/history")) showSaid(rest);
    else if (IS("/undo")) { int count = undoLast(&output); compareAllChanged(); x51AddText(&output, count ? "undid the file changes from the last prompt (shell commands are not undone)\n" : "nothing to undo\n"); }
    else if (IS("/diff")) {
        if (!addRepositoryChanges(&output)) {       // without git, at least what is known here
            addChanges(&output);
            if (!output.length) x51AddText(&output, "no git repository here, and the tools have changed no files in this conversation\n");
            else say(ToneQuiet, "no git repository here; what the tools have changed in this conversation:\n");
        }
    }
    else if (IS("/rewind")) {
        int number = atoi(rest);
        if (!*rest || !countUndoPrompts(historyEpoch)) showPrompts();
        else if (number < 1 || number > countUndoPrompts(historyEpoch)) say(ToneQuiet, "usage: /rewind <1-%d>  (/rewind lists the prompts)\n", countUndoPrompts(historyEpoch));
        else free(goBackTo(number - 1, "rewound to before prompt"));
    }
    else if (IS("/retry")) {
        int count = countUndoPrompts(historyEpoch);
        if (!count) say(ToneQuiet, "nothing to retry (prompts sent since the session was opened, cleared or compacted can be retried)\n");
        else {
            again = goBackTo(count - 1, "retrying prompt");
            if (isFullScreen) { sayBytes(ToneUser, again, strlen(again)); say(ToneUser, "\n"); }
            runRequest(again);
        }
    }
    else if (IS("/plan")) {
        if (*rest && strcmp(rest, "on") != 0 && strcmp(rest, "off") != 0) say(ToneQuiet, "usage: /plan [on|off]\n");
        else {
            isPlanning = *rest ? strcmp(rest, "on") == 0 : !isPlanning;
            prepareInstructions(NULL);
            say(ToneQuiet, isPlanning ? "plan mode is on: nothing is changed, the model plans instead\n" : "plan mode is off\n");
        }
    }
    else if (IS("/todos")) x51AddFormat(&output, "%s\n", todos.length ? todos.bytes : "no todo list yet (the model creates one for multi-step work)");
    else if (IS("/cd")) {
        char full[X51_LONGEST_PATH];
        makeAbsolute(*rest ? rest : ".", full);
        if (chdir(full) < 0) say(ToneProblem, "cd: %s: %s\n", rest, strerror(errno));
        else { prepareInstructions(&output); say(ToneQuiet, "working directory: %s\n", instructionsFolder); }
    }
    else if (IS("/init")) createInstructions(&output);
    else if (IS("/memory")) {
        X51Text files = { 0 };
        int count = prepareInstructions(&files);
        if (count) x51AddFormat(&output, "reloaded %d instructions file(s) into the system prompt:\n%s", count, x51TextOf(&files));
        else x51AddText(&output, "no AGENTS.md or CLAUDE.md found (in ~/.agentiloop, or from here up to the project's root); /init creates one, # <note> adds a note\n");
        x51FreeText(&files);
    }
    else if (IS("/commands")) listOwnCommands(&output);
    else if (IS("/hooks")) listHooks(&output);
    else if (IS("/mcp")) listServers(&output);
    else if (IS("/setup")) setUpAgain();
    else if (IS("/help")) {
        sayBytes(ToneQuiet, helpText, sizeof helpText - 1);
        if (isFullScreen) say(ToneQuiet, "\nEnter sends, Option-Enter begins a new line, Escape stops an answer.\nPage Up, Page Down and the wheel scroll; Up and Down bring back what you said before.\nA click opens a link, dragging copies text. Control-F hides or shows the changed files, which a window of 100 columns has room for.\nControl-V puts in the picture whose path was copied. Control-C ends.\n");
    } else say(ToneQuiet, "unknown command %s (try /help)\n", line);
    #undef IS
    sayText(ToneQuiet, &output);
    free(again);
    return isEnd;
}

static void converse(void) {
    X51Text line = { 0 };
    learnLimits();
    loadSaid();
    char here[X51_LONGEST_PATH];
    fprintf(stderr, "AgentiLoop for X51 in %s, with %s (%s) at %s, session %s.\nSay what you want. /help tells more, control-C stops an answer, or ends.\n", getcwd(here, sizeof here) ? here : "?", service.model[0] ? service.model : "no model", providerName, service.address, session.identifier);
    replay();
    for (;;) {
        wasInterrupted = 0;
        fputs("\n> ", stdout);
        fflush(stdout);
        if (!readTyped(&line)) {
            if (wasInterrupted) fputs("\n", stdout);        // control-C where nothing is going on: the end
            break;
        }
        char *typed = copyOf(x51TextOf(&line)), *words = typed + strspn(typed, " \t");
        if (*words) keepSaid(words);
        const int isEnd = *words && followWords(words);
        free(typed);
        if (isEnd) break;
    }
    x51FreeText(&line);
}

// MARK: - The whole screen: the conversation, and below it a box to type in and a line that tells how things are

// What is shown is a row of entries. An answer is Markdown; code and changes of files are rows
// already; the rest is text. Each is laid out anew when it or the width changes.
typedef struct { enum Tone tone; X51Text text; Rows code, rows; int hasCode, columns, hasRoom; } Entry;     // hasRoom: an empty row before it
static Entry *entries;
static int entryCount, entryCapacity, isEntryOpen;  // isEntryOpen: what comes next goes on in the last one
static int scrolledUp, rowTotal;                    // rows
static X51Text draft;
static size_t draftPlace;
static int draftTop;                // the first of its rows in the box
static void placeInDraft(int row, int column);
static int asking;                                  // 1: the box is for the answer to a question, 2: which nobody should see
static int isWorking, isQueued, isEnding, question; // question: 1 while one waits for its answer, which it then is
static const char *questionTool, *questionInput;
static int choiceRow, choiceColumns[4];
static uint32_t workBegan, lastShown;
static int isStale;

// The files that the tools have changed, beside the conversation if there is room.
typedef struct { char *path, *full, *original; Rows rows; Difference difference; } Changed;    // original: NULL if there was none
static Changed *changedFiles;
static int changedCount, lastChanged, showsFiles = 1, filesScrolled, filesWidth;        // filesWidth: 0, or as it was dragged
static Rows filesHead, filesBody;
static int filesLaidWidth, filesStart;              // filesStart: the row of the last one that was changed

typedef struct { int row, column, rows, columns; } Area;
static Area areas[3];                               // of the conversation, the files and the box, as they were shown last
typedef struct { int row, start, end; const char *address; } LinkPlace;
#define MOST_LINK_PLACES 128
static LinkPlace linkPlaces[MOST_LINK_PLACES];
static int linkPlaceCount;
static struct { int isOn, isHeld, startRow, startColumn, row, column; Area area; } selection;
static int dragsDivider;

static const X51ScreenStyle tones[] = {
    [ToneAnswer] = { 0, 0, 0 }, [ToneUser] = { X51_PALETTE(4), 0, X51_MARK_BOLD }, [ToneTool] = { X51_PALETTE(6), 0, 0 }, [ToneToolProblem] = { X51_PALETTE(1), 0, 0 },
    [ToneDetail] = { X51_PALETTE(7), 0, X51_MARK_DIM }, [ToneQuiet] = { X51_PALETTE(8), 0, 0 }, [ToneProblem] = { X51_PALETTE(1), 0, 0 }
};

static Entry *addEntry(enum Tone tone) {
    if (entryCount == entryCapacity) entries = mustHave(realloc(entries, (size_t)(entryCapacity = entryCapacity ? entryCapacity * 2 : 128) * sizeof *entries));
    entries[entryCount] = (Entry){ .tone = tone };
    isEntryOpen = isStale = 1;
    return &entries[entryCount++];
}

static void endEntry(void) { isEntryOpen = 0; }

static void clearTranscript(void) {
    while (entryCount) { Entry *entry = &entries[--entryCount]; x51FreeText(&entry->text); freeRows(&entry->code); freeRows(&entry->rows); }
    while (changedCount) { Changed *changed = &changedFiles[--changedCount]; free(changed->path); free(changed->full); free(changed->original); freeRows(&changed->rows); }
    isEntryOpen = scrolledUp = rowTotal = lastChanged = filesScrolled = filesLaidWidth = linkPlaceCount = 0;
}

static void sayBytes(enum Tone tone, const char *bytes, size_t count) {
    if ((outputForm == OutputEvents && !isAskingPermission) || !count) return;
    if (!isFullScreen) {        // only the answer is what another program may want
        FILE *stream = tone == ToneAnswer && !outputForm ? stdout : stderr;
        fwrite(bytes, 1, count, stream);
        fflush(stream);
        return;
    }
    const int goesOn = isEntryOpen && entryCount && entries[entryCount - 1].tone == tone;
    if (!goesOn && tone == ToneProblem && count > 7 && strncmp(bytes, "agent: ", 7) == 0) { bytes += 7; count -= 7; }    // who says so is clear here
    Entry *entry = goesOn ? &entries[entryCount - 1] : addEntry(tone);
    for (size_t index = 0; index < count; index++) x51AddBytes(&entry->text, bytes[index] == '\t' && tone != ToneAnswer ? "    " : &bytes[index], bytes[index] == '\t' && tone != ToneAnswer ? 4 : bytes[index] != '\r');
    entry->columns = 0;
    isStale = 1;
}

// Rows that are ready. They belong to this from now on.
static void sayRows(Rows *rows) {
    if (outputForm != OutputEvents && isFullScreen) {
        Entry *entry = addEntry(ToneDetail);
        entry->code = *rows;
        entry->hasCode = 1;
        isEntryOpen = 0;
        return;
    }
    const int hasColors = getenv("TERM") && !getenv("NO_COLOR") && isatty(2);
    #define PARTS(color) (unsigned)((color) >> 16 & 255), (unsigned)((color) >> 8 & 255), (unsigned)((color) & 255)
    for (int index = 0; index < rows->count && outputForm != OutputEvents; index++) {
        const Row *row = &rows->rows[index];
        const int isHead = strncmp(x51TextOf(&row->text), "⎿", 3) == 0;
        if (isHead) fputs("   ", stderr);
        else if (hasColors && row->paper && row->spanCount > 1) fprintf(stderr, "\x1b[48;2;%u;%u;%um\x1b[38;2;%u;%u;%um", PARTS(row->paper), PARTS(row->spans[1].style.ink));     // the colour of its sign
        else if (hasColors) fputs("\x1b[2m", stderr);
        for (const char *place = x51TextOf(&row->text); *place; place++) fputc((unsigned char)*place < ' ' || *place == 127 ? '?' : *place, stderr);      // nothing in it may steer the terminal
        fputs(hasColors && row->paper ? "\x1b[K\x1b[0m\n" : hasColors && !isHead ? "\x1b[0m\n" : "\n", stderr);
    }
    #undef PARTS
    fflush(stderr);
    freeRows(rows);
}

// How many bytes of the text go in a row, broken between words if it can be; *next is where the one after it begins.
static size_t fitRow(const char *text, int columns, const char **next) {
    const char *place = text, *space = NULL;
    for (int used = 0; *place && *place != '\n';) {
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
    *next = *place ? place + 1 : NULL;
    return (size_t)(place - text);
}

static void layEntry(Entry *entry, int columns) {
    if (entry->columns == columns) return;
    entry->columns = columns;
    freeRows(&entry->rows);
    if (entry->hasCode) { for (int index = 0; index < entry->code.count; index++) addRowsOf(&entry->rows, &entry->code.rows[index], columns, "  "); return; }
    const char *text = x51TextOf(&entry->text);
    if (entry->tone == ToneAnswer) { addMarkdown(&entry->rows, text, columns); return; }
    static const char *const signs[] = { [ToneAnswer] = "", [ToneUser] = "> ", [ToneTool] = "  ", [ToneToolProblem] = "  ", [ToneDetail] = "  ", [ToneQuiet] = "· ", [ToneProblem] = "! " };
    int prefix = columns > 8 ? 2 : 0, isFirst = 1;
    for (const char *place = text; place && (*place || isFirst); isFirst = 0) {
        const char *start = place;
        size_t length = fitRow(start, columns - prefix, &place);
        Row *row = addRow(&entry->rows);
        if (prefix) addWords(row, isFirst ? signs[entry->tone] : "  ", tones[entry->tone]);
        addSpan(row, start, length, tones[entry->tone], 0);
    }
}

static void putRow(int y, int column, int limit, const Row *row, char *const *links) {
    int used = 0;
    size_t place = 0;
    for (int index = 0; index < row->spanCount && used < limit; index++) {
        const Span *span = &row->spans[index];
        char *part = mustHave(strndup(row->text.bytes + place, span->length));
        X51ScreenStyle style = span->style;
        if (row->paper) style.paper = row->paper;
        int width = x51PutText(y, column + used, limit - used, part, style);
        if (span->link && links && linkPlaceCount < MOST_LINK_PLACES) linkPlaces[linkPlaceCount++] = (LinkPlace){ y, column + used, column + used + width, links[span->link - 1] };
        used += width;
        place += span->length;
        free(part);
    }
    if (row->paper && used < limit) x51FillScreen(y, column + used, 1, limit - used, ' ', (X51ScreenStyle){ 0, row->paper, 0 });
}

static void showTranscript(int rows, int columns) {         // `columns` has the one with the place in it
    int total = 0, inside = columns - 2, hasAny = 0;
    for (int index = 0; index < entryCount; index++) {
        Entry *entry = &entries[index];
        layEntry(entry, inside);
        entry->hasRoom = hasAny && entry->rows.count;
        total += entry->rows.count + entry->hasRoom;
        hasAny |= entry->rows.count > 0;
    }
    if (scrolledUp && total > rowTotal) scrolledUp += total - rowTotal;     // stay on what is being read
    rowTotal = total;
    if (scrolledUp > total - rows) scrolledUp = total - rows;
    if (scrolledUp < 0) scrolledUp = 0;
    int row = total > rows ? rows - total + scrolledUp : 0;
    for (int index = 0; index < entryCount && row < rows; index++) {
        const Entry *entry = &entries[index];
        row += entry->hasRoom;
        if (row + entry->rows.count <= 0) { row += entry->rows.count; continue; }
        for (int number = 0; number < entry->rows.count && row < rows; number++, row++) if (row >= 0) putRow(row, 1, inside, &entry->rows.rows[number], entry->rows.links);
    }
    if (total > rows && scrolledUp) {           // how far up
        int size = rows * rows / total > 1 ? rows * rows / total : 1, top = (rows - size) * (total - rows - scrolledUp) / (total - rows);
        x51FillScreen(top, columns - 1, size, 1, 0x2590, tones[ToneQuiet]);
    }
}

// MARK: The files that were changed

static const X51ScreenStyle addedStyle = { X51_COLOR(0x7EE787), 0, 0 }, removedStyle = { X51_COLOR(0xFF7B72), 0, 0 }, boldStyle = { 0, 0, X51_MARK_BOLD };

static void addCounts(Row *row, Difference difference, int width) {     // at the right, if there is a width
    char text[2][16];
    snprintf(text[0], sizeof text[0], "+%d", difference.added);
    snprintf(text[1], sizeof text[1], "-%d", difference.removed);
    int used = widthOf(x51TextOf(&row->text), row->text.length) + (int)strlen(text[0]) + (int)strlen(text[1]) + 1;
    do addWords(row, " ", tones[ToneAnswer]); while (++used < width);
    addWords(row, text[0], addedStyle);
    addWords(row, " ", tones[ToneAnswer]);
    addWords(row, text[1], removedStyle);
}

static void layFiles(int width) {
    if (filesLaidWidth == width) return;
    char text[64];
    Difference all = { 0, 0 };
    filesLaidWidth = width;
    freeRows(&filesHead);
    freeRows(&filesBody);
    for (int index = 0; index < changedCount; index++) { all.added += changedFiles[index].difference.added; all.removed += changedFiles[index].difference.removed; }
    snprintf(text, sizeof text, "%d file%s changed", changedCount, changedCount == 1 ? "" : "s");
    Row *row = addRow(&filesHead);
    addWords(row, text, boldStyle);
    addCounts(row, all, 0);
    for (int index = 0; index < changedCount; index++) {
        const Changed *changed = &changedFiles[index];
        const char *name = changed->path;
        int room = width - 14, isCut = 0;
        while (widthOf(name, strlen(name)) > (room > 4 ? room : 4) - isCut) { x51ReadLetter(&name); isCut = 1; }        // its end says the most
        row = addRow(&filesHead);
        if (isCut) addWords(row, "…", tones[ToneQuiet]);
        addWords(row, name, index == lastChanged ? boldStyle : tones[ToneAnswer]);
        addCounts(row, changed->difference, width);
        if (index == lastChanged) filesStart = filesBody.count;
        row = addRow(&filesBody);
        for (int column = 0; column < width; column++) addWords(row, "─", tones[ToneQuiet]);
        row = addRow(&filesBody);
        addWords(row, changed->path, boldStyle);
        addCounts(row, changed->difference, 0);
        for (int number = 0; number < changed->rows.count; number++) addRowsOf(&filesBody, &changed->rows.rows[number], width, "");
    }
}

static void showFiles(int column, int columns, int rows) {
    int inside = columns - 2, room;
    x51FillScreen(0, column, rows, 1, 0x2502, tones[ToneQuiet]);
    layFiles(inside);
    for (int row = 0; row < filesHead.count && row < rows; row++) putRow(row, column + 2, inside, &filesHead.rows[row], NULL);
    room = rows - filesHead.count;
    int start = filesStart + filesScrolled, last = filesBody.count - room;
    if (start > last) start = last;
    if (start < 0) start = 0;
    filesScrolled = start - filesStart;
    for (int row = 0; row < room && start + row < filesBody.count; row++) putRow(filesHead.count + row, column + 2, inside, &filesBody.rows[start + row], NULL);
}

static void compareChanged(Changed *changed, const char *now) {
    freeRows(&changed->rows);
    changed->difference = addDifference(&changed->rows, changed->path, changed->original, now, 400, 0);
    filesLaidWidth = filesScrolled = 0;
}

static void forgetChanged(int index) {
    free(changedFiles[index].path); free(changedFiles[index].full); free(changedFiles[index].original);
    freeRows(&changedFiles[index].rows);
    memmove(changedFiles + index, changedFiles + index + 1, (size_t)(--changedCount - index) * sizeof *changedFiles);
    lastChanged = changedCount ? changedCount - 1 : 0;
    filesLaidWidth = 0;
}

// A tool has changed a file: shows how, and keeps it for the list. `before` is NULL if there was none.
static void noteChange(const char *path, const char *before, const char *after) {
    char full[X51_LONGEST_PATH], here[X51_LONGEST_PATH];
    Rows rows = { NULL, 0, NULL, 0 };
    makeAbsolute(path, full);
    size_t length = getcwd(here, sizeof here) ? strlen(here) : 0;
    const char *shown = length > 1 && strncmp(full, here, length) == 0 && full[length] == '/' ? full + length + 1 : full;
    addDifference(&rows, shown, before, after, 40, 1);
    sayRows(&rows);
    if (!isFullScreen) return;
    int index = 0;
    while (index < changedCount && strcmp(changedFiles[index].full, full) != 0) index++;
    if (index == changedCount) {
        changedFiles = mustHave(realloc(changedFiles, (size_t)(changedCount + 1) * sizeof *changedFiles));
        changedFiles[changedCount++] = (Changed){ copyOf(shown), copyOf(full), before ? copyOf(before) : NULL, { NULL, 0, NULL, 0 }, { 0, 0 } };
    }
    compareChanged(&changedFiles[index], after);
    lastChanged = index;
    if (!changedFiles[index].difference.added && !changedFiles[index].difference.removed) forgetChanged(index);     // as it was at first
}

// After something was undone.
static void compareAllChanged(void) {
    for (int index = changedCount - 1; index >= 0; index--) {
        X51Text now = { 0 };
        int status = readWholeFile(changedFiles[index].full, &now);
        if (!status) compareChanged(&changedFiles[index], x51TextOf(&now));
        if (status || (!changedFiles[index].difference.added && !changedFiles[index].difference.removed)) forgetChanged(index);
        x51FreeText(&now);
    }
}

// MARK: What is selected with the mouse, and links

static int selectedPart(int row, int *start, int *end) {       // of a row; whether there is any
    int first = selection.startRow, last = selection.row, from = selection.startColumn, to = selection.column;
    if (last < first || (last == first && to < from)) { int other = first; first = last; last = other; other = from; from = to; to = other; }
    if (!selection.isOn || row < first || row > last) return 0;
    *start = row == first ? from : selection.area.column;
    *end = row == last ? to + 1 : selection.area.column + selection.area.columns;
    return 1;
}

static void showSelection(void) {
    int start, end;
    for (int row = selection.area.row; row < selection.area.row + selection.area.rows; row++) if (selectedPart(row, &start, &end)) x51ReverseOnScreen(row, start, end - start);
}

static void copySelection(void) {
    X51Text text = { 0 };
    int start, end;
    for (int row = selection.area.row; row < selection.area.row + selection.area.rows; row++) {
        if (!selectedPart(row, &start, &end)) continue;
        if (text.length) x51AddText(&text, "\n");
        size_t before = text.length;
        for (int column = start; column < end; column++) {
            char bytes[5];
            uint32_t letter = x51LetterOnScreen(row, column);
            if (letter) x51AddBytes(&text, bytes, (size_t)x51WriteLetter(letter == 0xA0 ? ' ' : letter, bytes));
        }
        while (text.length > before && text.bytes[text.length - 1] == ' ') text.bytes[--text.length] = 0;
    }
    if (text.length && copyToClipboard(text.bytes, (int)text.length) < 0) say(ToneProblem, "it could not be copied\n");
    x51FreeText(&text);
}

static void openAddress(const char *address) {
    char *copy = copyOf(address);       // it belongs to a row, and those change
    pid_t child = fork();
    if (child == 0) {
        if (fork()) _exit(0);           // nobody waits for the browser
        char *const arguments[] = { strstr(copy, "://") ? "/Apps/Browser" : "/System/Programs/open", copy, NULL };
        int nothing = open("/dev/null", O_RDWR);
        setpgid(0, 0);
        signal(SIGINT, SIG_DFL);
        signal(SIGPIPE, SIG_DFL);
        signal(SIGWINCH, SIG_DFL);
        dup2(nothing, 0); dup2(nothing, 1); dup2(nothing, 2);
        execvp(arguments[0], arguments);
        _exit(127);
    }
    if (child > 0) { while (waitpid(child, NULL, 0) < 0 && errno == EINTR) {} say(ToneQuiet, "↗ %s\n", copy); }
    else say(ToneProblem, "could not open %s: %s\n", copy, strerror(errno));
    free(copy);
}

static int isIn(const Area *area, int row, int column) { return row >= area->row && row < area->row + area->rows && column >= area->column && column < area->column + area->columns; }

static void useMouse(const X51ScreenEvent *event) {
    const int row = event->row, column = event->column, isOverFiles = isIn(&areas[1], row, column), change = event->key == X51MouseWheelUp ? 3 : -3;
    switch (event->key) {
    case X51MouseWheelUp: case X51MouseWheelDown:
        selection.isOn = 0;
        if (isOverFiles) filesScrolled -= change; else scrolledUp += change;
        break;
    case X51MousePress:
        selection.isOn = 0;
        if (event->button) break;
        if (question && row == choiceRow) for (int index = 0; index < 3; index++) if (column >= choiceColumns[index] && column < choiceColumns[index + 1] - 2) { question = "yna"[index]; return; }
        for (int index = 0; index < linkPlaceCount; index++) if (linkPlaces[index].row == row && column >= linkPlaces[index].start && column < linkPlaces[index].end) { openAddress(linkPlaces[index].address); return; }
        if (!question && isIn(&areas[2], row, column)) placeInDraft(draftTop + row - areas[2].row, column - areas[2].column);
        if (isOverFiles && column == areas[1].column) { dragsDivider = 1; return; }
        for (int index = 0; index < 3; index++) if (isIn(&areas[index], row, column)) { selection.area = areas[index]; selection.isHeld = 1; selection.startRow = selection.row = row; selection.startColumn = selection.column = column; break; }
        break;
    case X51MouseDrag:
        if (dragsDivider) { filesWidth = x51ScreenColumns() - column; break; }
        if (!selection.isHeld) break;
        const Area *area = &selection.area;
        selection.row = row < area->row ? area->row : row >= area->row + area->rows ? area->row + area->rows - 1 : row;
        selection.column = column < area->column ? area->column : column >= area->column + area->columns ? area->column + area->columns - 1 : column;
        selection.isOn = selection.isOn || selection.row != selection.startRow || selection.column != selection.startColumn;
        break;
    case X51MouseRelease:
        if (selection.isHeld && selection.isOn) copySelection();
        dragsDivider = selection.isHeld = 0;
        break;
    default: break;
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
            x51WriteLetter(asking == 2 ? 0x2022 : letter, bytes);
            x51PutText(firstRow + y - top, 4 + x, 2, bytes, tones[ToneAnswer]);
        }
        x += width;
    }
}

// What a tool wants to do, over everything else: the first lines of its input, and the answers there are.
#define QUESTION_LINES 12
static void showQuestion(int rows, int columns) {
    static const char *const choices[] = { " Yes ", " No ", " Always " };
    const X51ScreenStyle yellow = { X51_PALETTE(3), 0, 0 }, key = { X51_COLOR(0x101820), X51_PALETTE(3), 0 };
    const int width = columns - 4 < 80 ? columns - 4 : 80, inside = width - 4, left = (columns - width) / 2, most = rows - 5 < QUESTION_LINES ? rows - 5 : QUESTION_LINES;
    char text[160];
    int count = 0;
    for (const char *place = questionInput; place && *place; count++) fitRow(place, inside, &place);
    const int shown = count < most ? count : most, height = shown + (count > shown) + 4, top = (rows - height) / 2;
    x51FillScreen(top, left, height, width, ' ', tones[ToneAnswer]);
    x51PutFrame(top, left, height, width, yellow);
    snprintf(text, sizeof text, " ⚠ %s wants to run ", questionTool);
    x51PutText(top, left + 2, inside, text, (X51ScreenStyle){ yellow.ink, 0, X51_MARK_BOLD });
    const char *place = questionInput;
    for (int row = 0; row < shown; row++) {
        const char *start = place;
        char *line = mustHave(strndup(start, fitRow(start, inside, &place)));
        x51PutText(top + 1 + row, left + 2, inside, line, tones[ToneAnswer]);
        free(line);
    }
    if (count > shown) { snprintf(text, sizeof text, "… %d more lines", count - shown); x51PutText(top + 1 + shown, left + 2, inside, text, tones[ToneQuiet]); }
    int column = left + 2;
    choiceRow = top + height - 2;
    for (int index = 0; index < 3; index++) {
        const int room = left + width - 2 - column;
        choiceColumns[index] = column;
        const int used = room > 0 ? x51PutText(choiceRow, column, room, choices[index], key) : 0;
        if (used > 1) x51PutText(choiceRow, column + 1, 1, choices[index] + 1, (X51ScreenStyle){ key.ink, key.paper, X51_MARK_UNDERLINED | X51_MARK_BOLD });
        column += used + 2;
    }
    choiceColumns[3] = column;
}

static void showAll(void) {
    static const char *const spinner[] = { "⠋", "⠙", "⠹", "⠸", "⠼", "⠴", "⠦", "⠧", "⠇", "⠏" };
    const X51ScreenStyle quiet = tones[ToneQuiet], frame = { isWorking ? X51_PALETTE(8) : X51_PALETTE(4), 0, 0 };
    int columns = x51ScreenColumns(), rows = x51ScreenRows(), inside = columns - 6, caretRow, caretColumn, endRow, endColumn;
    char text[X51_LONGEST_PATH + 400], here[X51_LONGEST_PATH];
    if (inside < 8 || rows < 6) { x51ClearScreen(); x51PlaceCaret(-1, 0); x51ShowScreen(); return; }
    x51ClearScreen();
    layDraft(draft.length, inside, &endRow, &endColumn, -1, 0, 0);
    layDraft(draftPlace, inside, &caretRow, &caretColumn, -1, 0, 0);
    int most = rows / 3 > 1 ? rows / 3 : 1, boxRows = endRow + 1 < most ? endRow + 1 : most, boxTop = rows - boxRows - 3;
    int hasFiles = showsFiles && changedCount && columns >= 100, filesColumns = filesWidth ? filesWidth : columns * 2 / 5 > 90 ? 90 : columns * 2 / 5;
    if (filesColumns > columns - 40) filesColumns = columns - 40;
    if (filesColumns < 36) filesColumns = 36;
    if (!hasFiles) filesColumns = 0;
    linkPlaceCount = 0;
    showTranscript(boxTop, columns - filesColumns);
    if (hasFiles) showFiles(columns - filesColumns, filesColumns, boxTop);
    areas[0] = (Area){ 0, 1, boxTop, columns - filesColumns - 2 };
    areas[1] = (Area){ 0, columns - filesColumns, boxTop, filesColumns };
    areas[2] = (Area){ boxTop + 1, 4, boxRows, inside };
    x51PutFrame(boxTop, 0, boxRows + 2, columns, frame);
    {
        int top = caretRow >= boxRows ? caretRow - boxRows + 1 : 0, ignored;
        draftTop = top;
        x51PutText(boxTop + 1, 2, 1, "❯", frame);
        if (!draft.length) x51PutText(boxTop + 1, 4, inside, isWorking ? "" : asking ? "Your answer" : "Say what you want", (X51ScreenStyle){ X51_PALETTE(8), 0, X51_MARK_DIM });
        layDraft(draftPlace, inside, &ignored, &ignored, top, boxRows, boxTop + 1);
        x51PlaceCaret(question ? -1 : boxTop + 1 + caretRow - top, 4 + caretColumn);
    }
    uint32_t passed = x51Milliseconds() - workBegan;
    char elapsed[24];
    if (passed < 60000) snprintf(elapsed, sizeof elapsed, "%us", (unsigned)(passed / 1000)); else snprintf(elapsed, sizeof elapsed, "%um %02us", (unsigned)(passed / 60000), (unsigned)(passed / 1000 % 60));
    if (question) snprintf(text, sizeof text, "%s Waiting for approval %s · y, n or a; Escape stops", spinner[passed / 100 % 10], elapsed);
    else if (isWorking) snprintf(text, sizeof text, "%s %s %s%s%s%s%s", spinner[passed / 100 % 10], activity, elapsed, wasInterrupted ? "" : " · Escape stops", isQueued ? " · sent when this is done" : "", speed[0] && columns >= 100 ? " · " : "", columns >= 100 ? speed : "");
    else if (asking) snprintf(text, sizeof text, "Enter answers · Escape cancels");
    else snprintf(text, sizeof text, "/help · control-C ends%s%s%s", changedCount && columns >= 100 ? " · control-F files" : "", speed[0] ? " · " : "", speed);
    int used = 2 + x51PutText(rows - 1, 1, columns - 2, text, quiet);
    if (scrolledUp) used += 3 + x51PutText(rows - 1, used + 1, columns - used - 2, "↓ more below", tones[ToneTool]);
    for (int form = 0; form < 3; form++) {          // as much of it as there is room for
        const char *model = service.model[0] ? service.model : "no model", *planning = isPlanning ? "planning · " : "";
        if (form == 0) snprintf(text, sizeof text, "%s%s · %s · %s · %u tokens", planning, providerName, model, getcwd(here, sizeof here) ? here : "?", (unsigned)(totalInput + totalOutput));
        else if (form == 1) snprintf(text, sizeof text, "%s%s · %u tokens", planning, model, (unsigned)(totalInput + totalOutput));
        else snprintf(text, sizeof text, "%s%s", planning, model);
        int width = widthOf(text, strlen(text));
        if (used + width + 1 > columns) continue;
        x51PutText(rows - 1, columns - width - 1, width, text, quiet);
        break;
    }
    if (question) showQuestion(rows, columns);
    showSelection();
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

// Puts the caret on the letter there, or after the last one of that row.
static void placeInDraft(int row, int column) {
    size_t best = draftPlace;
    for (size_t place = 0;; place = letterAfter(place)) {
        int atRow, atColumn;
        layDraft(place, x51ScreenColumns() - 6, &atRow, &atColumn, -1, 0, 0);
        if (atRow == row && atColumn <= column) best = place;
        if (place >= draft.length || atRow > row) break;
    }
    draftPlace = best;
}

// Up or down in the draft, or from its first or last row on to what was said before.
static void moveUpOrDown(int isDown) {
    if (asking) return;
    int columns = x51ScreenColumns() - 6, row, column, lastRow, atColumn;
    layDraft(draftPlace, columns, &row, &column, -1, 0, 0);
    layDraft(draft.length, columns, &lastRow, &atColumn, -1, 0, 0);
    if (isDown ? row == lastRow : row == 0) {
        if (isDown ? saidPlace >= saidCount : saidPlace == 0) return;
        saidPlace += isDown ? 1 : -1;
        setDraft(saidPlace < saidCount ? said[saidPlace] : "");
        return;
    }
    placeInDraft(row + (isDown ? 1 : -1), column);
}

// The clipboard has only text; a picture is the path of one.
static void pastePicture(void) {
    int length = 0;
    char *text = readClipboard(&length), *path = text ? mustHave(strndup(text, (size_t)length)) : copyOf("");
    struct X51FileInformation information;
    char full[X51_LONGEST_PATH];
    const char *ending = strrchr(path, '.');
    path[strcspn(path, "\r\n")] = 0;
    if (strlen(path) < sizeof full) makeAbsolute(path, full); else full[0] = 0;
    int isPicture = ending && (strcasecmp(ending, ".png") == 0 || strcasecmp(ending, ".jpg") == 0 || strcasecmp(ending, ".jpeg") == 0 || strcasecmp(ending, ".gif") == 0 || strcasecmp(ending, ".webp") == 0);
    if (isPicture && !strchr(full, ' ') && x51FileInformation(full, &information, 1) == 0 && information.kind == X51KindFile) { insertDraft("@"); insertDraft(full); insertDraft(" "); }
    else say(ToneProblem, "no image on the clipboard\n");
    free(path);
    free(text);
}

static void useKey(const X51ScreenEvent *event) {
    uint32_t key = event->key;
    int page = x51ScreenRows() - 6;
    selection.isOn = 0;
    if (question) {
        if (key == 'y' || key == 'Y' || key == 'n' || key == 'N' || key == 'a' || key == 'A') question = tolower((int)key);
        else if (key == X51KeyEscape) { question = 'n'; wasInterrupted = 1; strcpy(activity, "Cancelling"); }     // all of the request
        if (key != X51KeyPageUp && key != X51KeyPageDown) return;
    }
    if (event->modifiers & X51_MODIFIER_CONTROL && key < 128) {
        switch (key) {
        case 'a': draftPlace = 0; break;
        case 'e': draftPlace = draft.length; break;
        case 'b': draftPlace = letterBefore(draftPlace); break;
        case 'f': showsFiles = !showsFiles; break;
        case 'v': pastePicture(); break;
        case 'u': removeDraft(0, draft.length); break;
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
        else if (asking || (draft.length && x51TextOf(&draft)[strspn(x51TextOf(&draft), " \t\n")])) isQueued = 1;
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
    case X51KeyEscape: if (isWorking || asking) { wasInterrupted = 1; if (!asking) strcpy(activity, "Cancelling"); } break;
    default:
        if ((key == 'v' || key == 'V') && event->modifiers & X51_MODIFIER_OPTION) { pastePicture(); break; }
        if (key >= ' ' && key < X51KeyEnter && !(event->modifiers & X51_MODIFIER_OPTION)) { char bytes[5]; x51WriteLetter(key, bytes); insertDraft(bytes); isQueued = 0; }
        break;
    }
}

static void takeEvent(const X51ScreenEvent *event) {
    isStale = 1;
    if (event->kind == X51EventKey) useKey(event);
    else if (event->kind == X51EventPaste && !question) { insertDraft(event->text); isQueued = 0; }
    else if (event->kind == X51EventEnd) { isEnding = wasInterrupted = 1; if (question) question = 'n'; }
    else if (event->kind == X51EventMouse) useMouse(event);
}

int tend(void) {
    X51ScreenEvent event;
    if (!isFullScreen) return wasInterrupted;
    while (!isEnding && x51ReadScreenEvent(&event, 0)) takeEvent(&event);
    uint32_t passed = x51Milliseconds() - lastShown;
    if (passed >= (isStale ? 40 : 100)) showAll();
    return wasInterrupted;
}

static int askOnScreen(const char *toolName, const char *input) {
    X51ScreenEvent event;
    question = 1;
    questionTool = toolName;
    questionInput = input;
    while (question == 1 && !wasInterrupted) {
        showAll();
        if (x51ReadScreenEvent(&event, 100)) takeEvent(&event);
    }
    int choice = wasInterrupted ? 'n' : question;
    question = 0;
    showAll();
    return choice;
}

// A question of the agent's own, answered in the box. Whether there was an answer; an empty one is one.
static int askInBox(const char *text, char *line, int capacity, int isSecret) {
    X51ScreenEvent event;
    char *kept = copyOf(x51TextOf(&draft));         // what was being typed waits
    const int wasQueued = isQueued, wasWorking = isWorking;
    say(ToneQuiet, "%s\n", text);
    setDraft("");
    isQueued = isWorking = wasInterrupted = scrolledUp = 0;
    asking = 1 + isSecret;
    while (!isQueued && !wasInterrupted && !isEnding && !wantsEnd) {
        showAll();
        if (x51ReadScreenEvent(&event, -1)) takeEvent(&event);
    }
    int isRead = isQueued && !wasInterrupted && !isEnding && !wantsEnd;
    if (isRead) {
        const char *words = x51TextOf(&draft) + strspn(x51TextOf(&draft), " \t\n");
        X51Text shown = { 0 };
        strlcpy(line, words, (size_t)capacity);
        for (size_t end = strlen(line); end && strchr(" \t\n", line[end - 1]);) line[--end] = 0;
        for (const char *place = line; isSecret && *place;) { x51ReadLetter(&place); x51AddText(&shown, "•"); }
        x51AddText(&shown, isSecret ? "" : line);
        x51AddText(&shown, "\n");
        if (*line) sayText(ToneUser, &shown); else x51FreeText(&shown);
    }
    if (draft.length) memset(draft.bytes, 0, draft.length);
    setDraft(kept);
    free(kept);
    asking = 0;
    isQueued = wasQueued;
    isWorking = wasWorking;
    workBegan = x51Milliseconds();
    strcpy(activity, "Setting up");
    showAll();
    return isRead;
}

// From here on everything is shown on the whole screen. Whether there is one.
static int beginScreen(void) {
    if (x51OpenScreen(X51_SCREEN_MOUSE | X51_SCREEN_SIGNALS) < 0) return 0;
    isFullScreen = isWorking = 1;
    x51WhileWaiting = tend;
    workBegan = x51Milliseconds();
    strcpy(activity, "Starting");
    showAll();
    return 1;
}

static void endScreen(void) {
    if (!isFullScreen) return;
    x51CloseScreen();
    isFullScreen = 0;
    x51WhileWaiting = NULL;
}

static void converseOnScreen(void) {
    X51ScreenEvent event;
    say(ToneQuiet, "AgentiLoop for X51, at %s.\nSay what you want. /help tells more.\n", service.address);
    strcpy(activity, "Asking the server");
    showAll();
    learnLimits();
    loadSaid();
    replay();
    isWorking = wasInterrupted = 0;
    while (!isEnding && !wantsEnd) {
        if (!isQueued) {
            showAll();
            if (x51ReadScreenEvent(&event, -1)) takeEvent(&event);
            while (!isEnding && !wantsEnd && !isQueued && x51ReadScreenEvent(&event, 0)) takeEvent(&event);
            continue;
        }
        char *words = copyOf(x51TextOf(&draft)), *start = words + strspn(words, " \t\n");
        keepSaid(start);
        setDraft("");
        isQueued = scrolledUp = 0;
        endEntry();
        const char *slash = strpbrk(start, "/ \t\n") == start ? strpbrk(start + 1, "/ \t\n") : start;
        if (*start != '/' || (slash && *slash == '/')) { sayBytes(ToneUser, start, strlen(start)); say(ToneUser, "\n"); }     // a command is not repeated, a path that begins a request is
        endEntry();
        isWorking = 1;
        workBegan = x51Milliseconds();
        strcpy(activity, *start == '/' ? "Working" : "Thinking");
        showAll();
        isEnding |= followWords(start);
        endEntry();
        isWorking = 0;
        if (wasInterrupted) isQueued = 0;
        wasInterrupted = 0;
        free(words);
    }
    endScreen();
}

// MARK: - Start

static const char usageText[] =
    "usage: agent [options] [request ...]\n"
    "Without a request it holds a conversation, and goes on with the last one of this folder.\n"
    "Of a request, - is what is read from the input: cat notes | agent \"sum this up\" -\n"
    "  -p REQUEST            the same as a request; -p with anthropic, openai, omlx or codex is --provider\n"
    "  -m, --model MODEL     the model to use; as the last time if it is left out\n"
    "  -a ADDRESS            a server with OpenAI's interface\n"
    "  --provider NAME       anthropic, openai, omlx or codex (the ChatGPT plan of `codex login`);\n"
    "                        as the last time if it is left out\n"
    "  --yes, -y             asks for no permission; never remembered\n"
    "  --allow-tool NAMES    these are not asked about; mcp_* is all that begin so\n"
    "  --deny-tool NAMES     these are never run\n"
    "  --plan                changes nothing, only plans\n"
    "  -c, --continue        goes on with the last conversation of this folder\n"
    "  -r, --resume ID       goes on with that one\n"
    "  --new                 begins a new one\n"
    "  -C, --cwd FOLDER      works there\n"
    "  --max-turns N         answers of the model to one request; remembered, at first 50\n"
    "  --max-retries N       of a request that failed for a while; 3 if it is left out\n"
    "  --compact-at TOKENS   sums the conversation up from there on, 0: never; remembered\n"
    "  --append-system-prompt TEXT\n"
    "  --json, --stream-json the result of a request, or all that happens, as JSON\n"
    "  --no-mcp              starts no MCP servers\n"
    "  --tui, --no-tui       with the whole screen, or line by line (also --plain); remembered\n"
    "  --setup, --reset, --version, --help\n"
    "In the environment: AGENTILOOP_PROVIDER, _MODEL, _YES, _TUI, _PLAN, _MAX_RETRIES, _COMPACT_AT,\n"
    "_NO_MCP, _APPEND_SYSTEM_PROMPT, _HOME (instead of ~/.agentiloop), _SPEED (tells how fast it was),\n"
    "_LOG=debug (the tokens and time of each answer).\n";

static int isOption(const char *option, const char *name, const char *otherName) { return strcmp(option, name) == 0 || (otherName && strcmp(option, otherName) == 0); }

static void printResult(int isDone) {
    X51Text result = { 0 };
    x51AddText(&result, outputForm == OutputEvents ? "{\"type\":\"result\",\"result\":" : "{\"result\":"); x51AddJsonText(&result, x51TextOf(&lastWords));
    x51AddFormat(&result, ",\"is_error\":%s,\"session_id\":", isDone ? "false" : "true"); x51AddJsonText(&result, session.identifier);
    x51AddText(&result, ",\"provider\":"); x51AddJsonText(&result, providerName);
    x51AddText(&result, ",\"model\":"); x51AddJsonText(&result, service.model);
    x51AddFormat(&result, ",\"usage\":{\"requests\":%u,\"input_tokens\":%u,\"output_tokens\":%u,\"cache_read_tokens\":%u,\"cache_write_tokens\":%u}", (unsigned)requestCount, (unsigned)totalInput, (unsigned)totalOutput, (unsigned)totalCacheRead, (unsigned)totalCacheWritten);
    if (!isDone) { x51AddText(&result, ",\"error\":"); x51AddJsonText(&result, wasInterrupted ? "interrupted" : x51TextOf(&lastProblem)); }
    endEvent(&result);
}

// Whether a setting of the environment says yes.
static int isOn(const char *name) {
    static const char *const words[] = { "0", "false", "no", "off", "n", "f" };
    const char *value = setting(name);
    for (int index = 0; value && index < 6; index++) if (strcasecmp(value, words[index]) == 0) return 0;
    return value != NULL;
}

// A number from 0 on. -1: it is none.
static int readNumber(const char *text) { return *text && !text[strspn(text, "0123456789")] && strlen(text) < 10 ? atoi(text) : -1; }

static int stopStart(const char *format, const char *what) {
    endScreen();
    fprintf(stderr, format, what);
    return 1;
}

int main(int count, char **arguments) {
    const char *address = NULL, *model = NULL, *provider = NULL, *resumed = NULL, *folder = NULL, **words = mustHave(calloc((size_t)count + 1, sizeof *words));
    const char *wrong = NULL;
    int isInputEmpty = 0, isWrong = 0, isPlain = 0, wantsScreen = 0, isNew = 0, goesOn = 0, setsUp = 0, resets = 0, hasServers = !isOn("AGENTILOOP_NO_MCP"), wordCount = 0, inputCount = 0, areWords = 0, status;
    X51Text prompt = { 0 }, notes = { 0 };
    retryLimit = turnLimit = -1;
    for (int index = 1; index < count && !isWrong; index++) {
        char name[48];
        const char *option = arguments[index], *value = index + 1 < count ? arguments[index + 1] : NULL, *equals = strncmp(option, "--", 2) == 0 ? strchr(option, '=') : NULL;
        int takesValue = 1;
        if (areWords || *option != '-' || !option[1]) { inputCount += strcmp(option, "-") == 0 && !areWords; words[wordCount++] = option; continue; }
        if (strcmp(option, "--") == 0) { areWords = 1; continue; }
        if (equals && equals - option < (int)sizeof name) { snprintf(name, sizeof name, "%.*s", (int)(equals - option), option); option = name; value = equals + 1; }     // --name=value
        if (isOption(option, "--help", "-h")) { fputs(usageText, stdout); return 0; }
        if (isOption(option, "--version", "-V")) { puts("agent " VERSION " for X51"); return 0; }
        if (isOption(option, "-p", NULL) && value) { if (isProvider(value)) provider = value; else words[wordCount++] = value; }
        else if (isOption(option, "-m", "--model") && value) model = value;
        else if (isOption(option, "-a", NULL) && value) address = value;
        else if (isOption(option, "--provider", NULL) && value) provider = value;
        else if (isOption(option, "--allow-tool", NULL) && value) addPatterns(&allowed, value);
        else if (isOption(option, "--deny-tool", NULL) && value) addPatterns(&forbidden, value);
        else if (isOption(option, "-r", "--resume") && value) resumed = value;
        else if (isOption(option, "-C", "--cwd") && value) folder = value;
        else if (isOption(option, "--max-turns", NULL) && value) isWrong = (turnLimit = readNumber(value)) < 1;
        else if (isOption(option, "--max-retries", NULL) && value) isWrong = (retryLimit = readNumber(value)) < 0;
        else if (isOption(option, "--compact-at", NULL) && value) isWrong = (compactsAt = readNumber(value)) < 0;
        else if (isOption(option, "--append-system-prompt", NULL) && value) addedInstructions = value;
        else {
            takesValue = 0;
            if (isOption(option, "--yes", "-y")) allowsAll = 1;
            else if (isOption(option, "--plain", "--no-tui")) isPlain = 1;
            else if (isOption(option, "--tui", NULL)) wantsScreen = 1;
            else if (isOption(option, "--plan", NULL)) isPlanning = 1;
            else if (isOption(option, "--continue", "-c")) goesOn = 1;
            else if (isOption(option, "--new", NULL)) isNew = 1;
            else if (isOption(option, "--setup", NULL)) setsUp = 1;
            else if (isOption(option, "--reset", NULL)) resets = 1;
            else if (isOption(option, "--no-mcp", NULL)) hasServers = 0;
            else if (isOption(option, "--json", NULL) && !outputForm) outputForm = OutputJson;
            else if (isOption(option, "--stream-json", NULL) && !outputForm) outputForm = OutputEvents;
            else isWrong = 1;
            isWrong |= equals != NULL;
        }
        if (isWrong) wrong = arguments[index];
        if (!equals) index += takesValue;
    }
    // What was not said may be in the environment.
    if (!provider && !address) provider = setting("AGENTILOOP_PROVIDER");
    if (!model) model = setting("AGENTILOOP_MODEL");
    if (!addedInstructions) addedInstructions = setting("AGENTILOOP_APPEND_SYSTEM_PROMPT");
    allowsAll |= isOn("AGENTILOOP_YES");
    isPlanning |= isOn("AGENTILOOP_PLAN");
    const int isAskedScreen = wantsScreen || (isOn("AGENTILOOP_TUI") && !wordCount && !isPlain);
    if (retryLimit < 0 && setting("AGENTILOOP_MAX_RETRIES")) isWrong |= (retryLimit = readNumber(setting("AGENTILOOP_MAX_RETRIES"))) < 0;
    if (compactsAt < 0 && setting("AGENTILOOP_COMPACT_AT")) isWrong |= (compactsAt = readNumber(setting("AGENTILOOP_COMPACT_AT"))) < 0;
    if (retryLimit < 0) retryLimit = RETRY_LIMIT;
    if (isWrong || (isNew && (goesOn || resumed)) || (goesOn && resumed) || (wantsScreen && (wordCount || isPlain)) || (outputForm && !wordCount) || (setsUp && (resets || wordCount)) || (resets && wordCount)) {
        if (wrong) fprintf(stderr, "agent: `%s` is no option, or its value is missing or wrong\n", wrong);
        else if (isWrong) fputs("agent: AGENTILOOP_MAX_RETRIES and AGENTILOOP_COMPACT_AT must be numbers from 0 on\n", stderr);
        else fputs(outputForm && !wordCount ? "agent: --json and --stream-json need a request\n" : "agent: these options cannot be used together\n", stderr);
        fputs(usageText, stderr);
        return 2;
    }
    if (provider && !isProvider(provider)) {
        fprintf(stderr, "agent: unknown provider `%s` (anthropic, openai, omlx or codex)\n", provider);
        return 2;
    }
    if (provider) provider = isProvider(provider);
    const char *logs = setting("AGENTILOOP_LOG");
    isLogging = logs && (hasWithin(logs, "debug") || hasWithin(logs, "trace"));
    if (folder && chdir(folder) < 0) { perror(folder); return 1; }
    if (resets) return resetAll();
    if (inputCount) {
        char bytes[4096];
        X51Text input = { 0 };
        for (ssize_t length; (length = read(0, bytes, sizeof bytes)) > 0;) x51AddBytes(&input, bytes, (size_t)length);
        while (input.length && strchr(" \t\r\n", input.bytes[input.length - 1])) input.bytes[--input.length] = 0;
        isInputEmpty = !input.length;
        if (isInputEmpty) { fputs("agent: `-` asks for the prompt text on stdin, but stdin was empty\n", stderr); if (!outputForm) return 1; }
        for (int index = 0; index < wordCount; index++) if (strcmp(words[index], "-") == 0) words[index] = isInputEmpty ? "-" : input.bytes;
    }
    for (int index = 0; index < wordCount; index++) x51AddFormat(&prompt, "%s%s", index ? inputCount ? "\n\n" : " " : "", words[index]);
    loadSettings();
    loadLast();
    if (turnLimit < 1) turnLimit = last.turnLimit > 0 ? last.turnLimit : TURN_LIMIT;
    if (compactsAt < 0) compactsAt = last.compactsAt;
    isInteractive = isatty(0) && !inputCount;
    const int converses = !prompt.length;
    if (!provider && !address && isProvider(last.provider) && hasCredentials(last.provider)) provider = last.provider;
    signal(SIGINT, noteInterrupt);
    if (converses && !isPlain && (isAskedScreen || last.screen) && !beginScreen() && wantsScreen) { fprintf(stderr, "agent: --tui needs the whole screen of a Terminal\n"); return 1; }
    if (setsUp ? setUp() : !chooseService(address, model, provider)) {
        if (setsUp) return stopStart("agent: setup cancelled; nothing was saved%s\n", "");
        if (provider && strcmp(provider, "codex") == 0) return stopStart("agent: %s\n", serverProblem);
        if (!isInteractive || !converses || provider) return stopStart("agent: no key for %s is set up; run agent --setup, or name a server with -a\n", provider ? provider : "a model");
        if (setUp()) return stopStart("agent: setup cancelled; nothing was saved%s\n", "");
    }
    if (model) strlcpy(service.model, model, sizeof service.model);
    wasInterrupted = 0;
    if ((status = x51ControlNetwork(X51NetworkWait, 10000)) < 0) return stopStart("agent: %s\n", strerror(-status));
    beginSession();
    // A conversation goes on with the last one of its folder; a single request only if it is asked to.
    if (resumed) { if (!resumeSession(resumed, &notes)) return stopStart("agent: %s", x51TextOf(&notes)); x51ClearText(&notes); }
    else if (goesOn || (converses && !isNew)) {
        const int isAsked = goesOn;
        goesOn = continueSession();
        if (goesOn && !isAsked && strcmp(session.provider, providerName) != 0) { forgetFrom(0); beginSession(); goesOn = 0; }     // it was with another kind of server
        if (isAsked && !goesOn) x51AddText(&notes, "no previous session for this folder; starting fresh\n");
    }
    if (resumed || goesOn) {
        const char *title = "";
        if (!model && session.model[0] && strcmp(session.provider, providerName) == 0) strlcpy(service.model, session.model, sizeof service.model);
        for (int index = messageCount - 1; index >= 0; index--) if (!history[index].isAssistant && history[index].blocks && history[index].blocks->kind == BlockText) title = history[index].blocks->text;
        x51AddFormat(&notes, "resumed session %s (%d messages): %.*s\n", session.identifier, messageCount, firstLineOf(title, 60), title);
    }
    X51Text files = { 0 };
    prepareInstructions(&files);
    for (const char *line = x51TextOf(&files); *line; line += strcspn(line, "\n") + 1) x51AddFormat(&notes, "instructions: %.*s\n", (int)strcspn(line + 2, "\n"), line + 2);
    x51FreeText(&files);
    loadHooks(&notes);
    if (countHooks()) x51AddFormat(&notes, "hooks: %d loaded (/hooks lists them)\n", countHooks());
    if (isPlanning) x51AddText(&notes, "plan mode is on: nothing is changed, the model plans instead (/plan turns it off)\n");
    sayText(ToneQuiet, &notes);
    if (hasServers) { strcpy(activity, "Starting the MCP servers"); startServers(); }
    prepareTools();
    if (countServers()) {
        X51Text list = { 0 };
        int failedCount = 0;
        listServers(&list);
        for (const char *line = x51TextOf(&list); *line; line += strcspn(line, "\n") + 1) if (strncmp(line, "✗", 3) == 0) { failedCount++; x51AddFormat(&notes, "mcp: %.*s\n", (int)strcspn(line, "\n"), line); }
        say(ToneQuiet, "mcp: %d server(s) connected, %d tool(s)\n", countServers() - failedCount, countServerTools());
        x51FreeText(&list);
        sayText(ToneProblem, &notes);
    }
    // Remembered for the next time: the model always, how it looks only if it was a conversation.
    if (converses) {
        if (!isGuest) strlcpy(last.provider, providerName, sizeof last.provider);
        if (isFullScreen || isPlain) last.screen = isFullScreen;
        last.turnLimit = turnLimit;
        last.compactsAt = compactsAt;
    }
    keepSettings();
    int hasFailed = 0;
    if (!converses) {
        if (isInputEmpty) x51AddText(&lastProblem, "`-` asks for the prompt text on stdin, but stdin was empty");
        hasFailed = isInputEmpty || !runRequest(prompt.bytes);
        if (outputForm) printResult(!hasFailed);
    } else if (isFullScreen) converseOnScreen();
    else converse();
    stopServers();
    return hasFailed;
}
