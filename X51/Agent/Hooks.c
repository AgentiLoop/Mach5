// Commands of the user's that are run around tools: hooks.json in ~/.agentiloop and in the
// project's .agentiloop, with PreToolUse, PostToolUse and Stop. Each gets JSON about what happens
// as its input. One that ends with 2 has something to say to the model, and before a tool it forbids it.
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "Agent.h"

#define HOOK_MILLISECONDS 60000
#define LONGEST_TOLD 20000      // of a tool's output, to a hook
#define LONGEST_MESSAGE 4000    // of a hook, to the model
enum HookEvent { HookBefore, HookAfter, HookEnd };
static const char *const eventNames[] = { "PreToolUse", "PostToolUse", "Stop" };
typedef struct { enum HookEvent event; ToolPatterns tools; char *command, *source; } Hook;
static Hook *hooks;
static int hookCount;

void addPatterns(ToolPatterns *patterns, const char *text) {
    while (text && *(text += strspn(text, ", \t\n"))) {
        size_t length = strcspn(text, ","), kept = length;
        while (kept && strchr(" \t\n", text[kept - 1])) kept--;
        patterns->patterns = mustHave(realloc(patterns->patterns, (size_t)(patterns->count + 1) * sizeof *patterns->patterns));
        patterns->patterns[patterns->count++] = mustHave(strndup(text, kept));
        text += length;
    }
}
int patternsMatch(const ToolPatterns *patterns, const char *tool) {
    for (int index = 0; index < patterns->count; index++) {
        const char *pattern = patterns->patterns[index];
        size_t length = strlen(pattern);
        if (pattern[length - 1] == '*' ? strncmp(tool, pattern, length - 1) == 0 : strcmp(tool, pattern) == 0) return 1;
    }
    return 0;
}

static void readHooks(const char *path, X51Text *problems) {
    X51Text text = { 0 };
    int status = readWholeFile(path, &text);
    X51Json *file = status ? NULL : x51ReadJson(x51TextOf(&text), text.length);
    const X51Json *events = x51JsonMember(file, "hooks");
    if (!status && !file) x51AddFormat(problems, "%s: it is not JSON\n", path);
    else if (status && status != ENOENT && status != ENOTDIR) x51AddFormat(problems, "%s: %s\n", path, strerror(status));
    for (const X51Json *member = events ? events->first : NULL; member; member = member->next) {
        int event = 0;
        while (event < 3 && strcmp(member->name, eventNames[event]) != 0) event++;
        if (event == 3) { x51AddFormat(problems, "%s: unknown hook event `%s` (PreToolUse, PostToolUse, Stop)\n", path, member->name); continue; }
        for (const X51Json *entry = member->first; entry; entry = entry->next) {
            const char *command = x51JsonTextOf(entry, "command");
            if (!command || !command[strspn(command, " \t\n")]) { x51AddFormat(problems, "%s: %s hook with an empty command\n", path, member->name); continue; }
            hooks = mustHave(realloc(hooks, (size_t)(hookCount + 1) * sizeof *hooks));
            hooks[hookCount] = (Hook){ (enum HookEvent)event, { NULL, 0 }, copyOf(command), copyOf(path) };
            addPatterns(&hooks[hookCount++].tools, x51JsonTextOf(entry, "matcher"));
        }
    }
    x51FreeJson(file);
    x51FreeText(&text);
}

void loadHooks(X51Text *problems) {
    char path[X51_LONGEST_PATH];
    readHooks(agentPath("hooks.json", path), problems);
    makeAbsolute(".agentiloop/hooks.json", path);
    readHooks(path, problems);
}
int countHooks(void) { return hookCount; }

void listHooks(X51Text *output) {
    if (!hookCount) x51AddText(output, "no hooks configured (add .agentiloop/hooks.json or ~/.agentiloop/hooks.json)\n");
    for (int index = 0; index < hookCount; index++) {
        X51Text tools = { 0 };
        for (int number = 0; number < hooks[index].tools.count; number++) x51AddFormat(&tools, "%s%s", number ? "," : "", hooks[index].tools.patterns[number]);
        x51AddFormat(output, "%-12s %-20s %s  (%s)\n", eventNames[hooks[index].event], hooks[index].event == HookEnd ? "" : tools.length ? tools.bytes : "*", hooks[index].command, hooks[index].source);
        x51FreeText(&tools);
    }
}

static void addCut(X51Text *text, const char *source, size_t limit) {
    size_t length = strlen(source), kept = length;
    if (length > limit) for (kept = limit; kept && (source[kept] & 0xC0) == 0x80;) kept--;
    x51AddBytes(text, source, kept);
    if (kept < length) x51AddFormat(text, "…[%u more bytes]", (unsigned)(length - kept));
}

// Whether it has something to say, which is then added to the message.
static int runHook(const Hook *hook, const char *tool, const X51Text *payload, X51Text *message) {
    char name[48], path[X51_LONGEST_PATH];
    int ends[2][2], status = 0, isStopped = 0;
    X51Text said[2] = { { 0 }, { 0 } };
    // What it is told is in a file: a hook that does not read it holds up nothing.
    snprintf(name, sizeof name, "hook-%d", (int)getpid());
    mkdir(agentPath("", path), 0700);
    if (writeWholeFile(agentPath(name, path), x51TextOf(payload), payload->length)) return 0;
    if (pipe(ends[0]) < 0) return 0;
    if (pipe(ends[1]) < 0) { close(ends[0][0]); close(ends[0][1]); return 0; }
    fflush(stdout);
    pid_t child = fork();
    if (child == 0) {
        char *const arguments[] = { "sh", "-c", hook->command, NULL };
        setpgid(0, 0);
        signal(SIGINT, SIG_DFL);
        int told = open(path, O_RDONLY);
        dup2(told, 0); dup2(ends[0][1], 1); dup2(ends[1][1], 2);
        close(told);
        for (int index = 0; index < 2; index++) { close(ends[index][0]); close(ends[index][1]); }
        setenv("AGENTILOOP_HOOK_EVENT", eventNames[hook->event], 1);
        setenv("AGENTILOOP_TOOL", tool, 1);
        execvp("sh", arguments);
        _exit(127);
    }
    close(ends[0][1]);
    close(ends[1][1]);
    if (child > 0) setpgid(child, child);
    uint32_t begun = x51Milliseconds();
    int hasEnded = child <= 0;
    while (child > 0 && (ends[0][0] >= 0 || ends[1][0] >= 0)) {
        int ready = 0;
        if (tend() || x51Milliseconds() - begun > HOOK_MILLISECONDS) { isStopped = 1; break; }
        for (int index = 0; index < 2; index++) {
            char bytes[2048];
            struct X51PollEntry entry = { ends[index][0], X51_POLL_READ, 0 };
            if (ends[index][0] < 0 || x51Poll(&entry, 1, 0) <= 0) continue;
            ssize_t count = read(ends[index][0], bytes, sizeof bytes);
            ready = 1;
            if (count <= 0) { close(ends[index][0]); ends[index][0] = -1; continue; }
            for (ssize_t place = 0; place < count; place++) if (!bytes[place]) bytes[place] = '?';
            if (said[index].length < LONGEST_TOLD) x51AddBytes(&said[index], bytes, (size_t)count);
        }
        if (ready) continue;
        if (hasEnded) break;            // something it left running holds on to them
        if (waitpid(child, &status, WNOHANG) == child) hasEnded = 1; else x51Sleep(10);
    }
    for (int index = 0; index < 2; index++) if (ends[index][0] >= 0) close(ends[index][0]);
    if (isStopped && !hasEnded) kill(-child, SIGKILL);
    while (!hasEnded && waitpid(child, &status, 0) < 0 && errno == EINTR) {}
    unlink(path);
    int speaks = child > 0 && !isStopped && WIFEXITED(status) && WEXITSTATUS(status) == 2;
    if (speaks) {
        X51Text *words = said[1].length ? &said[1] : &said[0];
        while (words->length && strchr(" \t\r\n", words->bytes[words->length - 1])) words->bytes[--words->length] = 0;
        if (words->length) addCut(message, words->bytes, LONGEST_MESSAGE); else x51AddFormat(message, "hook `%s` exited 2", hook->command);
    }
    x51FreeText(&said[0]);
    x51FreeText(&said[1]);
    return speaks;
}

static void beginPayload(X51Text *payload, enum HookEvent event) {
    char here[X51_LONGEST_PATH];
    x51AddFormat(payload, "{\"event\":\"%s\",\"cwd\":", eventNames[event]);
    x51AddJsonText(payload, getcwd(here, sizeof here) ? here : "");
}
static int isFor(const Hook *hook, enum HookEvent event, const char *tool) { return hook->event == event && (!hook->tools.count || patternsMatch(&hook->tools, tool)); }

int runHooksBefore(const char *tool, const char *input, X51Text *message) {
    for (int index = 0; index < hookCount && !wasInterrupted; index++) {
        X51Text payload = { 0 };
        if (!isFor(&hooks[index], HookBefore, tool)) continue;
        beginPayload(&payload, HookBefore);
        x51AddText(&payload, ",\"tool\":"); x51AddJsonText(&payload, tool);
        x51AddFormat(&payload, ",\"input\":%s}", input);
        X51Text words = { 0 };
        int forbids = runHook(&hooks[index], tool, &payload, &words);
        if (forbids) x51AddFormat(message, "(`%s`): %s", hooks[index].command, x51TextOf(&words));
        x51FreeText(&payload);
        x51FreeText(&words);
        if (forbids) return 1;
    }
    return 0;
}

void runHooksAfter(const char *tool, const char *input, int isError, X51Text *output) {
    X51Text added = { 0 };
    for (int index = 0; index < hookCount && !wasInterrupted; index++) {
        X51Text payload = { 0 }, cut = { 0 }, message = { 0 };
        if (!isFor(&hooks[index], HookAfter, tool)) continue;
        beginPayload(&payload, HookAfter);
        addCut(&cut, x51TextOf(output), LONGEST_TOLD);
        x51AddText(&payload, ",\"tool\":"); x51AddJsonText(&payload, tool);
        x51AddFormat(&payload, ",\"input\":%s,\"output\":", input); x51AddJsonText(&payload, x51TextOf(&cut));
        x51AddFormat(&payload, ",\"is_error\":%s}", isError ? "true" : "false");
        if (runHook(&hooks[index], tool, &payload, &message)) x51AddFormat(&added, "\n\n[PostToolUse hook `%s`]: %s", hooks[index].command, x51TextOf(&message));
        x51FreeText(&payload); x51FreeText(&cut); x51FreeText(&message);
    }
    x51AddText(output, x51TextOf(&added));
    x51FreeText(&added);
}

void runHooksAtEnd(const char *reason) {
    for (int index = 0; index < hookCount; index++) {
        X51Text payload = { 0 }, ignored = { 0 };
        if (hooks[index].event != HookEnd) continue;
        beginPayload(&payload, HookEnd);
        x51AddText(&payload, ",\"stop_reason\":"); x51AddJsonText(&payload, reason);
        x51AddText(&payload, "}");
        runHook(&hooks[index], "", &payload, &ignored);
        x51FreeText(&payload); x51FreeText(&ignored);
    }
}
