// Tools of others, by the Model Context Protocol: programs that are started here and spoken to
// through pipes, and servers on the network (Streamable HTTP, and the older kind with a stream of
// events). They are named in ~/.agentiloop/mcp.json and the project's .mcp.json.
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "Agent.h"
#include "X51Http.h"
#include "X51Screen.h"
#include "X51Secure.h"

#define START_MILLISECONDS 90000
#define CALL_MILLISECONDS 600000
#define SLOW_CALL_MILLISECONDS 900000   // of a program or a stream, which may ask the user something meanwhile
#define STREAM_POST_MILLISECONDS 180000
#define LONGEST_ARGUMENTS (1u << 20)
#define LONGEST_LINE (10u << 20)
#define LONGEST_PART (1u << 20)
#define MOST_PAGES 20
#define MOST_RESOURCES 50

enum ServerKind { ServerProgram, ServerWeb, ServerStream };
typedef struct {
    char *name, *title;
    enum ServerKind kind;
    int isAlive, nextIdentifier, toolCount, resourceCount;
    char *problem;                      // why it is not there
    int process, input, output;         // of a program; of a stream, the process that listens to it
    X51Text received;                   // what came of a line that is not complete
    X51Text event;                      // of a stream: the data of the event that is coming
    int isOtherEvent;                   // which is not a message
    char address[2048], sessionName[256];
    X51Text headers;
    X51Json *resources, *prompts;       // the answers with their lists
    int asked;                          // the question that is still open while it starts
} Server;
static Server *servers;
static int isHelper;                    // this is the process that asks one server, and has nothing to do with keys and the screen
static int serverCount;
static ServerTool *serverTools;
static int serverToolCount;

int countServers(void) { return serverCount; }
int countServerTools(void) { return serverToolCount; }
const ServerTool *serverToolAt(int index) { return &serverTools[index]; }

static int isPlainName(const char *name) {
    for (const char *place = name; *place; place++) if (!isalnum((unsigned char)*place) && *place != '_' && *place != '-') return 0;
    return *name != 0;
}

// ${NAME} and ${NAME:-otherwise}. The caller frees it.
static char *expand(const char *text) {
    X51Text result = { 0 };
    for (const char *end; *text;) {
        if (strncmp(text, "${", 2) != 0 || !(end = strchr(text, '}'))) { x51AddBytes(&result, text++, 1); continue; }
        char *name = mustHave(strndup(text + 2, (size_t)(end - text - 2))), *otherwise = strstr(name, ":-");
        if (otherwise) *otherwise = 0;
        x51AddText(&result, getenv(name) ? getenv(name) : otherwise ? otherwise + 2 : "");
        free(name);
        text = end + 1;
    }
    char *expanded = copyOf(x51TextOf(&result));
    x51FreeText(&result);
    return expanded;
}

static void beginMessage(X51Text *text, const char *method) { x51AddFormat(text, "{\"jsonrpc\":\"2.0\",\"method\":\"%s\"", method); }

// MARK: - The ways to a server

// Whether this is the answer to that question.
static int isAnswer(const X51Json *message, int identifier) {
    const X51Json *name = x51JsonMember(message, "id");
    double number = x51JsonNumberOf(message, "id", -1);
    if (name && name->kind == X51JsonText) {        // some give the number back as text
        char *end;
        long written = strtol(name->text, &end, 10);
        number = end != name->text && !*end ? (double)written : -1;
    }
    return number == identifier && (x51JsonMember(message, "result") || x51JsonMember(message, "error"));
}

typedef struct { Server *server; int identifier, status, isStream; X51Text body; X51Json *answer, *last; } Reply;    // last: a message that is not the answer by its number

static void takeStatus(void *context, int status) { ((Reply *)context)->status = status; }
static void takeHeader(void *context, const char *name, const char *value) {
    Reply *reply = context;
    if (strcasecmp(name, "Mcp-Session-Id") == 0) strlcpy(reply->server->sessionName, value, sizeof reply->server->sessionName);
    if (strcasecmp(name, "Content-Type") == 0) reply->isStream = strncasecmp(value, "text/event-stream", 17) == 0;
}
// A stream of events may have others before the answer. One can be of several lines of data.
static void readEvents(Reply *reply, int isEnd) {
    char *place = reply->body.bytes, *end;
    while (place && !reply->answer) {
        size_t length = 0;
        for (end = place; *end; end += length) {        // up to an empty line
            length = strcspn(end, "\n") + 1;
            if (!end[length - 1]) { end += length - 1; break; }
            if (*end == '\n' || strncmp(end, "\r\n", 2) == 0) break;
        }
        if (!*end && !isEnd) break;
        X51Text data = { 0 };
        for (char *line = place; line < end; line += length) {
            length = strcspn(line, "\n");
            if (strncmp(line, "data:", 5) == 0) { char *words = line + 5 + (line[5] == ' '); x51AddFormat(&data, "%s%.*s", data.length ? "\n" : "", (int)(line + length - words), words); }
            length += line[length] == '\n';
        }
        X51Json *message = data.length ? x51ReadJson(data.bytes, data.length) : NULL;
        if (isAnswer(message, reply->identifier)) reply->answer = message;
        else if (message && message->kind == X51JsonObject) { x51FreeJson(reply->last); reply->last = message; }
        else x51FreeJson(message);
        x51FreeText(&data);
        if (!*end) { place = end; break; }
        place = end + (*end == '\r' ? 2 : 1);
    }
    if (!place) return;
    size_t rest = strlen(place);
    memmove(reply->body.bytes, place, rest + 1);
    reply->body.length = rest;
}
static int takeBody(void *context, const char *bytes, size_t count) {
    Reply *reply = context;
    if (reply->body.length + count > LONGEST_LINE) return 1;
    x51AddBytes(&reply->body, bytes, count);
    if (reply->isStream && reply->status >= 200 && reply->status < 300) readEvents(reply, 0);
    return (!isHelper && tend()) || reply->answer;
}

// Sends a message to a server on the network. Whether that worked; the answer, if it came with it.
static int post(Server *server, const char *body, size_t length, int identifier, X51Json **answer, X51Text *problem) {
    X51Text headers = { 0 };
    Reply reply = { .server = server, .identifier = identifier };
    x51AddText(&headers, "Content-Type: application/json\r\nAccept: application/json, text/event-stream\r\n");
    x51AddText(&headers, x51TextOf(&server->headers));
    if (server->sessionName[0]) x51AddFormat(&headers, "Mcp-Session-Id: %s\r\n", server->sessionName);
    X51HttpRequest request = { .method = "POST", .address = server->address, .headers = x51TextOf(&headers), .body = body, .bodyLength = length, .patience = server->kind == ServerStream ? STREAM_POST_MILLISECONDS : identifier ? CALL_MILLISECONDS : 30000,
                               .context = &reply, .answered = takeStatus, .headerReceived = takeHeader, .bodyReceived = takeBody };
    int status = x51RequestHttp(&request), isGood = status >= 200 && status < 300;
    if (isGood && reply.isStream && !reply.answer) {
        readEvents(&reply, 1);
        if (!reply.answer && server->kind == ServerWeb) { reply.answer = reply.last; reply.last = NULL; }   // a server that does not give the number back
    } else if (isGood && !reply.isStream && reply.body.length) {
        X51Json *message = x51ReadJson(reply.body.bytes, reply.body.length);
        if (isAnswer(message, identifier) || (message && message->kind == X51JsonObject && server->kind == ServerWeb)) reply.answer = message; else x51FreeJson(message);
    }
    x51FreeJson(reply.last);
    if (reply.answer) isGood = 1;       // the rest of the stream was not waited for
    if (!isGood) {
        if (status == 404 && server->sessionName[0]) { x51AddText(problem, "MCP session expired (404)"); server->sessionName[0] = 0; }
        else if (status > 0) x51AddFormat(problem, "HTTP %d: %.500s", status, x51TextOf(&reply.body));
        else x51AddText(problem, status == -X51ErrorNotFound ? "there is no such computer" : status == -X51ErrorNotSecure ? x51SecureProblem() : strerror(-status));
    }
    x51FreeText(&headers);
    x51FreeText(&reply.body);
    *answer = reply.answer;
    return isGood;
}

// The next line from a program or a stream. NULL: none came in time, or there will be no more.
static char *readLine(Server *server, uint32_t begun, uint32_t patience) {
    for (;;) {
        char *end = server->received.length ? memchr(server->received.bytes, '\n', server->received.length) : NULL;
        if (end) {
            size_t length = (size_t)(end - server->received.bytes), used = length && end[-1] == '\r' ? length - 1 : length;
            char *line = mustHave(strndup(server->received.bytes, used));
            server->received.length -= length + 1;
            memmove(server->received.bytes, end + 1, server->received.length + 1);
            return line;
        }
        char bytes[4096];
        struct X51PollEntry entry = { server->output, X51_POLL_READ, 0 };
        if (tend() || x51Milliseconds() - begun > patience) return NULL;
        if (x51Poll(&entry, 1, 50) <= 0) continue;
        ssize_t count = read(server->output, bytes, sizeof bytes);
        if (count <= 0 || server->received.length > LONGEST_LINE) { server->isAlive = 0; return NULL; }
        x51AddBytes(&server->received, bytes, (size_t)count);
    }
}

static int writeAll(int descriptor, const char *bytes, size_t length) {
    while (length) {
        ssize_t count = write(descriptor, bytes, length);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return 0;
        bytes += count;
        length -= (size_t)count;
    }
    return 1;
}

// Asks. The number of the question, 0: that failed, and why. A server on the network answers at once.
static int sendQuestion(Server *server, const char *method, const char *parameters, X51Json **answer, X51Text *problem) {
    X51Text body = { 0 };
    int identifier = ++server->nextIdentifier, isSent;
    *answer = NULL;
    if (!server->isAlive) { x51AddFormat(problem, "MCP server `%s` is no longer running", server->name); return 0; }
    beginMessage(&body, method);
    x51AddFormat(&body, ",\"id\":%d", identifier);
    if (parameters) x51AddFormat(&body, ",\"params\":%s", parameters);
    x51AddText(&body, "}");
    if (server->kind == ServerProgram) { x51AddText(&body, "\n"); isSent = writeAll(server->input, body.bytes, body.length); if (!isSent) { server->isAlive = 0; x51AddText(problem, "it reads no more"); } }
    else isSent = post(server, body.bytes, body.length, identifier, answer, problem);
    x51FreeText(&body);
    return isSent ? identifier : 0;
}

// A stream gives its messages as events: lines of data, which may be several, and an empty line after them.
// The message that this line ends, NULL if it ends none.
static X51Json *takeEventLine(Server *server, const char *line) {
    X51Json *message = NULL;
    if (*line) {
        if (strncmp(line, "event:", 6) == 0) server->isOtherEvent = strcmp(line + 6 + strspn(line + 6, " "), "message") != 0;
        else if (strncmp(line, "data:", 5) == 0) { if (server->event.length) x51AddText(&server->event, "\n"); x51AddText(&server->event, line + 5 + (line[5] == ' ')); }
        return NULL;
    }
    if (server->event.length && !server->isOtherEvent) message = x51ReadJson(server->event.bytes, server->event.length);
    x51ClearText(&server->event);
    server->isOtherEvent = 0;
    return message;
}

static X51Json *awaitAnswer(Server *server, int identifier, uint32_t patience, X51Text *problem) {
    uint32_t begun = x51Milliseconds();
    if (server->kind == ServerWeb) { x51AddText(problem, "it sent no answer"); return NULL; }
    if (patience == CALL_MILLISECONDS) patience = SLOW_CALL_MILLISECONDS;
    for (char *line; (line = readLine(server, begun, patience)); free(line)) {
        X51Json *message = server->kind == ServerStream ? takeEventLine(server, line) : *line ? x51ReadJson(line, strlen(line)) : NULL;
        if (isAnswer(message, identifier)) { free(line); return message; }
        x51FreeJson(message);
    }
    x51AddText(problem, wasInterrupted ? "interrupted" : server->isAlive ? "it did not answer in time" : "it ended before it answered");
    return NULL;
}

// Asks, and waits for the answer. NULL: there is none, and why.
static X51Json *ask(Server *server, const char *method, const char *parameters, uint32_t patience, X51Text *problem) {
    X51Json *answer;
    int identifier = sendQuestion(server, method, parameters, &answer, problem);
    return !identifier || answer ? answer : awaitAnswer(server, identifier, patience, problem);
}

static void tell(Server *server, const char *method) {
    X51Text body = { 0 }, ignored = { 0 };
    X51Json *answer = NULL;
    beginMessage(&body, method);
    x51AddText(&body, "}");
    if (server->kind == ServerProgram) { x51AddText(&body, "\n"); writeAll(server->input, body.bytes, body.length); }
    else post(server, body.bytes, body.length, 0, &answer, &ignored);
    x51FreeJson(answer);
    x51FreeText(&body);
    x51FreeText(&ignored);
}

// MARK: - Starting

// Whether there is such a program, where execvp looks for it.
static int isProgramThere(const char *name) {
    struct X51FileInformation information;
    const char *path = getenv("PATH") ? getenv("PATH") : "/System/Programs";
    if (strchr(name, '/')) return x51FileInformation(name, &information, 1) == 0;
    while (*path) {
        char candidate[X51_LONGEST_PATH];
        size_t length = strcspn(path, ":");
        if ((size_t)snprintf(candidate, sizeof candidate, "%.*s/%s", (int)length, path, name) < sizeof candidate && x51FileInformation(candidate, &information, 1) == 0) return 1;
        path += length + (path[length] == ':');
    }
    return 0;
}

static int startProgram(Server *server, const X51Json *settings) {
    const X51Json *list = x51JsonMember(settings, "args"), *environment = x51JsonMember(settings, "env");
    int in[2], out[2], count = 0, capacity = 2;
    for (const X51Json *argument = list ? list->first : NULL; argument; argument = argument->next) capacity++;
    char **arguments = mustHave(calloc((size_t)capacity, sizeof *arguments));
    arguments[0] = expand(x51JsonTextOf(settings, "command"));
    for (const X51Json *argument = list ? list->first : NULL; argument; argument = argument->next) if (argument->kind == X51JsonText) arguments[++count] = expand(argument->text);
    int isReady = isProgramThere(arguments[0]);
    if (!isReady) errno = ENOENT;
    if (isReady && pipe(in) < 0) isReady = 0;
    if (isReady && pipe(out) < 0) { int error = errno; close(in[0]); close(in[1]); errno = error; isReady = 0; }
    if (!isReady) { int error = errno; while (count >= 0) free(arguments[count--]); free(arguments); errno = error; return 0; }
    fflush(stdout);
    pid_t child = fork();
    if (child == 0) {
        int nothing = open("/dev/null", O_WRONLY);
        setpgid(0, 0);
        signal(SIGINT, SIG_DFL);
        signal(SIGPIPE, SIG_DFL);
        dup2(in[0], 0); dup2(out[1], 1); dup2(nothing, 2);
        close(nothing); close(in[0]); close(in[1]); close(out[0]); close(out[1]);
        for (const X51Json *member = environment ? environment->first : NULL; member; member = member->next) if (member->kind == X51JsonText) setenv(member->name, expand(member->text), 1);
        execvp(arguments[0], arguments);
        _exit(127);
    }
    close(in[0]);
    close(out[1]);
    server->input = in[1];
    server->output = out[0];
    server->process = child;
    int error = errno;
    if (child > 0) setpgid(child, child); else { close(in[1]); close(out[0]); }
    while (count >= 0) free(arguments[count--]);
    free(arguments);
    errno = error;
    return child > 0;
}

typedef struct { int descriptor, status; X51Text refused; } Passage;
static void notePassage(void *context, int status) { ((Passage *)context)->status = status; }
static int passOn(void *context, const char *bytes, size_t count) {
    Passage *passage = context;
    if (passage->status >= 200 && passage->status < 300) return !writeAll(passage->descriptor, bytes, count);
    if (passage->refused.length < 500) x51AddBytes(&passage->refused, bytes, count);
    return 0;
}

// The older kind: one connection that brings all answers, which a process of its own listens to.
static int startStream(Server *server, X51Text *problem) {
    int out[2];
    if (pipe(out) < 0) { x51AddText(problem, strerror(errno)); return 0; }
    fflush(stdout);
    pid_t child = fork();
    if (child == 0) {
        X51Text headers = { 0 };
        close(out[0]);
        setpgid(0, 0);
        signal(SIGINT, SIG_DFL);
        signal(SIGPIPE, SIG_DFL);
        x51WhileWaiting = NULL;
        x51AddFormat(&headers, "Accept: text/event-stream\r\n%s", x51TextOf(&server->headers));
        Passage passage = { .descriptor = out[1] };
        X51HttpRequest request = { .address = server->address, .headers = x51TextOf(&headers), .patience = 0x7FFFFFFF, .context = &passage, .answered = notePassage, .bodyReceived = passOn };
        int status = x51RequestHttp(&request);
        if (status < 200 || status >= 300) {        // as an event of its own, which says why there will be no others
            X51Text told = { 0 };
            x51AddText(&told, "event: http-error\ndata: ");
            if (status < 0) x51AddText(&told, status == -X51ErrorNotFound ? "there is no such computer" : status == -X51ErrorNotSecure ? x51SecureProblem() : strerror(-status));
            else x51AddFormat(&told, "HTTP %d: ", status);
            for (size_t index = 0; status > 0 && index < passage.refused.length && index < 500; index++) x51AddBytes(&told, (unsigned char)passage.refused.bytes[index] < ' ' ? " " : &passage.refused.bytes[index], 1);
            x51AddText(&told, "\n\n");
            writeAll(out[1], x51TextOf(&told), told.length);
        }
        _exit(0);
    }
    close(out[1]);
    server->output = out[0];
    server->process = child;
    if (child < 0) { close(out[0]); x51AddText(problem, strerror(errno)); return 0; }
    setpgid(child, child);
    return 1;
}

// Its first event says where the questions go.
static int awaitEndpoint(Server *server, X51Text *problem) {
    int isNext = 0, hasFailed = 0;
    uint32_t begun = x51Milliseconds();
    for (char *line; (line = readLine(server, begun, 30000)); free(line)) {
        if (strncmp(line, "event:", 6) == 0) { const char *name = line + 6 + strspn(line + 6, " "); isNext = strcmp(name, "endpoint") == 0; hasFailed = strcmp(name, "http-error") == 0; }
        if (hasFailed && strncmp(line, "data:", 5) == 0) { x51AddText(problem, line + 5 + strspn(line + 5, " ")); free(line); return 0; }
        if (!isNext || strncmp(line, "data:", 5) != 0) continue;
        const char *target = line + 5 + strspn(line + 5, " "), *host = strstr(server->address, "://"), *path = strchr(host + 3, '/');
        char address[sizeof server->address];
        size_t root = path ? (size_t)(path - server->address) : strlen(server->address), folder = root;
        for (const char *place = path; place && *place && *place != '?'; place++) if (*place == '/') folder = (size_t)(place - server->address);
        if (strstr(target, "://")) strlcpy(address, target, sizeof address);
        else snprintf(address, sizeof address, "%.*s%s%s", (int)(*target == '/' ? root : folder), server->address, *target == '/' ? "" : "/", target);
        strlcpy(server->address, address, sizeof server->address);
        free(line);
        return 1;
    }
    x51AddText(problem, wasInterrupted ? "interrupted" : server->isAlive ? "timed out after 30s waiting for the `endpoint` event" : "SSE stream closed before the `endpoint` event");
    return 0;
}

// The address, if it is one that may be used: what goes over the network must be secure.
static int readAddress(Server *server, const X51Json *settings, X51Text *problem) {
    char *address = expand(x51JsonTextOf(settings, "url"));
    const char *ending = x51JsonTextOf(settings, "httpEndpoint"), *host = strstr(address, "://");
    size_t hostLength = host ? strcspn(host + 3, ":/?") : 0;
    int isNear = 0;
    static const char *const near[] = { "localhost", "127.0.0.1", "10.0.51.1", "10.0.51.2" };     // the Mac underneath and X51 itself
    for (int index = 0; index < 4; index++) isNear |= hostLength == strlen(near[index]) && strncasecmp(host + 3, near[index], hostLength) == 0;
    int isGood = strncasecmp(address, "https://", 8) == 0 || (strncasecmp(address, "http://", 7) == 0 && isNear);
    if (!isGood) x51AddText(problem, strncasecmp(address, "http://", 7) == 0 ? "plain HTTP is only allowed for this computer; use HTTPS for remote servers" : "only HTTP/HTTPS URLs are supported");
    size_t length = strlen(address);
    while (ending && *ending == '/') ending++;
    if (ending && *ending) while (length && address[length - 1] == '/') length--;
    snprintf(server->address, sizeof server->address, "%.*s%s%s", (int)length, address, ending && *ending ? "/" : "", ending && *ending ? ending : "");
    free(address);
    return isGood;
}

// Everything of a list, which may come in several pages. NULL: it did not come. The caller frees it.
static X51Json *readList(Server *server, const char *method, const char *name) {
    X51Text problem = { 0 }, parameters = { 0 };
    X51Json *all = NULL, **end = NULL;
    for (int page = 0; page < MOST_PAGES; page++) {
        X51Json *answer = ask(server, method, parameters.length ? parameters.bytes : NULL, START_MILLISECONDS, &problem);
        const X51Json *result = x51JsonMember(answer, "result");
        X51Json *list = (X51Json *)x51JsonMember(result, name);
        const char *next = x51JsonTextOf(result, "nextCursor");
        x51ClearText(&parameters);
        if (next && *next) { x51AddText(&parameters, "{\"cursor\":"); x51AddJsonText(&parameters, next); x51AddText(&parameters, "}"); }
        if (!list || list->kind != X51JsonList) { x51FreeJson(answer); break; }
        if (!all) { all = mustHave(calloc(1, sizeof *all)); all->kind = X51JsonList; end = &all->first; }
        *end = list->first;                 // taken out of the answer
        list->first = NULL;
        while (*end) end = &(*end)->next;
        x51FreeJson(answer);
        if (!parameters.length) break;
    }
    x51FreeText(&problem);
    x51FreeText(&parameters);
    return all;
}

static void addTool(int number, const char *tool, const char *description, const char *schema, int changesThings) {
    ServerTool added = { .remoteName = copyOf(tool), .description = copyOf(description), .schema = copyOf(schema), .changesThings = changesThings, .server = number };
    if (number < 0) strlcpy(added.name, tool, sizeof added.name); else snprintf(added.name, sizeof added.name, "mcp_%s_%s", servers[number].name, tool);
    for (char *place = added.name; *place; place++) if (!isalnum((unsigned char)*place) && *place != '_' && *place != '-') *place = '_';
    serverTools = mustHave(realloc(serverTools, (size_t)(serverToolCount + 1) * sizeof *serverTools));
    serverTools[serverToolCount++] = added;
}

static void readTools(int number, const X51Json *list) {
    for (const X51Json *tool = list ? list->first : NULL; tool; tool = tool->next) {
        const char *name = x51JsonTextOf(tool, "name"), *words = x51JsonTextOf(tool, "description");
        const X51Json *schema = x51JsonMember(tool, "inputSchema"), *properties = x51JsonMember(schema, "properties");
        X51Text about = { 0 }, written = { 0 };
        if (!name || !isPlainName(name) || strlen(name) > 128) continue;
        if (words && *words) x51AddFormat(&about, "%.2000s (MCP server `%s`)", words, servers[number].name); else x51AddFormat(&about, "`%s` tool from MCP server `%s`", name, servers[number].name);
        // Models want a type and properties, which some servers leave out.
        x51AddText(&written, "{\"type\":\"object\"");
        for (const X51Json *member = schema ? schema->first : NULL; member; member = member->next) {
            if (strcmp(member->name, "type") == 0 || (member == properties && properties->kind != X51JsonObject)) continue;
            x51AddText(&written, ","); x51AddJsonText(&written, member->name); x51AddText(&written, ":"); x51AddJson(&written, member);
        }
        if (!properties || properties->kind != X51JsonObject) x51AddText(&written, ",\"properties\":{}");
        x51AddText(&written, "}");
        addTool(number, name, x51TextOf(&about), written.length > 100000 ? "{\"type\":\"object\",\"properties\":{}}" : x51TextOf(&written), !x51JsonIsTrue(x51JsonMember(tool, "annotations"), "readOnlyHint"));
        servers[number].toolCount++;
        x51FreeText(&about);
        x51FreeText(&written);
    }
}

// What a server says about itself at the start.
typedef struct { X51Json *answer, *tools, *resources, *prompts; } Found;
static const char greeting[] = "{\"protocolVersion\":\"2024-11-05\",\"capabilities\":{},\"clientInfo\":{\"name\":\"AgentiLoop\",\"version\":\"0.0.10\"}}";

static void readLists(Server *server, Found *found) {      // once it has answered the greeting
    const X51Json *able = x51JsonMember(x51JsonMember(found->answer, "result"), "capabilities");
    if (!x51JsonMember(found->answer, "result")) return;
    tell(server, "notifications/initialized");
    if (x51JsonMember(able, "tools")) found->tools = readList(server, "tools/list", "tools");
    if (x51JsonMember(able, "resources")) found->resources = readList(server, "resources/list", "resources");
    if (x51JsonMember(able, "prompts")) found->prompts = readList(server, "prompts/list", "prompts");
}

static void addMember(X51Text *text, const char *name, const X51Json *value) { if (value) { x51AddFormat(text, ",\"%s\":", name); x51AddJson(text, value); } }

// A server on the network is asked by a process of its own, so that a slow one holds up no other.
static int startHelper(Server *server, X51Text *problem) {
    int out[2];
    if (pipe(out) < 0) { x51AddText(problem, strerror(errno)); return 0; }
    fflush(stdout);
    pid_t child = fork();
    if (child == 0) {
        Found found = { NULL, NULL, NULL, NULL };
        X51Text text = { 0 }, trouble = { 0 };
        close(out[0]);
        setpgid(0, 0);
        signal(SIGINT, SIG_DFL);
        x51WhileWaiting = NULL;
        isHelper = 1;
        server->isAlive = 1;
        found.answer = ask(server, "initialize", greeting, START_MILLISECONDS, &trouble);
        readLists(server, &found);
        x51AddText(&text, "{\"session\":"); x51AddJsonText(&text, server->sessionName);
        x51AddText(&text, ",\"problem\":"); x51AddJsonText(&text, x51TextOf(&trouble));
        addMember(&text, "answer", found.answer); addMember(&text, "tools", found.tools); addMember(&text, "resources", found.resources); addMember(&text, "prompts", found.prompts);
        x51AddText(&text, "}\n");
        writeAll(out[1], x51TextOf(&text), text.length);
        _exit(0);
    }
    close(out[1]);
    server->output = out[0];
    server->process = child;
    if (child < 0) { close(out[0]); x51AddText(problem, strerror(errno)); return 0; }
    setpgid(child, child);
    server->nextIdentifier = 100;       // the numbers before are the helper's
    return 1;
}

static void readHelper(Server *server, Found *found, X51Text *problem) {
    char *line = readLine(server, x51Milliseconds(), START_MILLISECONDS);
    X51Json *all = line ? x51ReadJson(line, strlen(line)) : NULL;       // stays: the lists are parts of it
    const char *trouble = x51JsonTextOf(all, "problem");
    if (all) *found = (Found){ (X51Json *)x51JsonMember(all, "answer"), (X51Json *)x51JsonMember(all, "tools"), (X51Json *)x51JsonMember(all, "resources"), (X51Json *)x51JsonMember(all, "prompts") };
    if (x51JsonTextOf(all, "session")) strlcpy(server->sessionName, x51JsonTextOf(all, "session"), sizeof server->sessionName);
    x51AddText(problem, all ? trouble ? trouble : "" : wasInterrupted ? "interrupted" : "initialization timed out after 90 seconds");
    free(line);
    close(server->output);
    if (server->process > 0) { kill(-server->process, SIGKILL); waitpid(server->process, NULL, 0); }
    server->process = 0;
    server->isAlive = found->answer != NULL;
}

static void failServer(Server *server, const X51Text *problem) {
    server->problem = copyOf(x51TextOf(problem));
    server->isAlive = 0;
    if (server->process > 0) { kill(-server->process, SIGKILL); waitpid(server->process, NULL, 0); server->process = 0; }
}

// Starts it, without waiting for anything.
static void startServer(int number, const X51Json *settings) {
    Server *server = &servers[number];
    const char *transport = x51JsonTextOf(settings, "transport") ? x51JsonTextOf(settings, "transport") : x51JsonTextOf(settings, "type"), *address = x51JsonTextOf(settings, "url"), *command = x51JsonTextOf(settings, "command");
    X51Text problem = { 0 };
    int isStarted = 0;
    if (address && *address) {
        const X51Json *headers = x51JsonMember(settings, "headers");
        for (const X51Json *header = headers ? headers->first : NULL; header; header = header->next) {
            char *value = header->kind == X51JsonText ? expand(header->text) : NULL;
            if (value && !strpbrk(value, "\r\n") && !strpbrk(header->name, "\r\n:")) x51AddFormat(&server->headers, "%s: %s\r\n", header->name, value);
            free(value);
        }
        if (readAddress(server, settings, &problem)) {
            size_t length = strcspn(server->address, "?");
            while (length && server->address[length - 1] == '/') length--;
            int isOld = (transport && strcmp(transport, "sse") == 0) || x51JsonTextOf(settings, "sseEndpoint") || (length > 4 && strncmp(server->address + length - 4, "/sse", 4) == 0);
            server->kind = isOld ? ServerStream : ServerWeb;
            isStarted = isOld ? startStream(server, &problem) : startHelper(server, &problem);
        }
    } else if (command && *command) { isStarted = startProgram(server, settings); if (!isStarted) x51AddFormat(&problem, "failed to launch `%s`: %s", command, strerror(errno)); }
    else x51AddText(&problem, "no `command` or `url` configured");
    server->isAlive = isStarted;
    X51Json *none;
    if (isStarted && server->kind == ServerProgram && !(server->asked = sendQuestion(server, "initialize", greeting, &none, &problem))) isStarted = 0;
    if (!isStarted) failServer(server, &problem);
    x51FreeText(&problem);
}

static void finishServer(int number) {
    Server *server = &servers[number];
    Found found = { NULL, NULL, NULL, NULL };
    X51Text problem = { 0 };
    if (server->problem) return;
    if (server->kind == ServerWeb) readHelper(server, &found, &problem);
    else {
        if (server->kind == ServerProgram) {
            found.answer = awaitAnswer(server, server->asked, START_MILLISECONDS, &problem);
            if (!found.answer && server->isAlive && !wasInterrupted) { x51ClearText(&problem); x51AddText(&problem, "initialization timed out after 90 seconds"); }
        } else if (awaitEndpoint(server, &problem)) found.answer = ask(server, "initialize", greeting, START_MILLISECONDS, &problem);
        readLists(server, &found);
    }
    const X51Json *result = x51JsonMember(found.answer, "result"), *about = x51JsonMember(result, "serverInfo");
    if (found.answer && !result) x51AddFormat(&problem, "initialize failed: %s", x51JsonTextOf(x51JsonMember(found.answer, "error"), "message") ? x51JsonTextOf(x51JsonMember(found.answer, "error"), "message") : "no reason given");
    if (result) {
        X51Text title = { 0 };
        x51AddFormat(&title, "%s%s%s", x51JsonTextOf(about, "name") ? x51JsonTextOf(about, "name") : server->name, x51JsonTextOf(about, "version") ? " " : "", x51JsonTextOf(about, "version") ? x51JsonTextOf(about, "version") : "");
        server->title = copyOf(x51TextOf(&title));
        x51FreeText(&title);
        readTools(number, found.tools);
        server->resources = found.resources;
        server->prompts = found.prompts;
        for (const X51Json *one = server->resources ? server->resources->first : NULL; one; one = one->next) server->resourceCount++;
    } else failServer(server, &problem);
    x51FreeText(&problem);
}

void startServers(void) {
    char paths[2][X51_LONGEST_PATH];
    X51Json *files[2] = { NULL, NULL };
    agentPath("mcp.json", paths[0]);
    makeAbsolute(".mcp.json", paths[1]);
    signal(SIGPIPE, SIG_IGN);       // a server that ended is found out by the error
    for (int index = 0; index < 2; index++) {
        X51Text text = { 0 };
        if (readWholeFile(paths[index], &text) == 0 && !(files[index] = x51ReadJson(x51TextOf(&text), text.length))) {
            servers = mustHave(realloc(servers, (size_t)(serverCount + 1) * sizeof *servers));
            servers[serverCount++] = (Server){ .name = copyOf("config"), .problem = copyOf("it is not JSON"), .title = copyOf(paths[index]) };
        }
        x51FreeText(&text);
    }
    for (int index = 0; index < 2; index++) {
        const X51Json *list = x51JsonMember(files[index], "mcpServers"), *later = x51JsonMember(files[1], "mcpServers");
        for (const X51Json *member = list ? list->first : NULL; member && !wasInterrupted; member = member->next) {
            const X51Json *enabled = x51JsonMember(member, "enabled"), *starts = x51JsonMember(member, "autoStart");
            if (index == 0 && x51JsonMember(later, member->name)) continue;     // the project's is used
            if ((enabled && enabled->kind == X51JsonFalse) || (starts && starts->kind == X51JsonFalse) || x51JsonIsTrue(member, "disabled")) continue;
            servers = mustHave(realloc(servers, (size_t)(serverCount + 1) * sizeof *servers));
            servers[serverCount] = (Server){ .name = copyOf(member->name) };
            startServer(serverCount++, member);
        }
    }
    for (int index = 0; index < serverCount; index++) finishServer(index);
    x51FreeJson(files[0]);
    x51FreeJson(files[1]);
    X51Text about = { 0 };
    int count = 0;
    for (int index = 0; index < serverCount; index++) for (const X51Json *one = servers[index].resources ? servers[index].resources->first : NULL; one && count < MOST_RESOURCES; one = one->next, count++) {
        x51AddFormat(&about, "%s\n- %s %s (%s)", count ? "" : "Read a resource from a connected MCP server. Available:", servers[index].name, x51JsonTextOf(one, "uri") ? x51JsonTextOf(one, "uri") : "", x51JsonTextOf(one, "name") ? x51JsonTextOf(one, "name") : "");
    }
    if (count) addTool(-1, "mcp_read_resource", x51TextOf(&about), "{\"type\":\"object\",\"properties\":{\"server\":{\"type\":\"string\",\"description\":\"MCP server name\"},\"uri\":{\"type\":\"string\",\"description\":\"Resource URI\"}},\"required\":[\"server\",\"uri\"]}", 0);
    x51FreeText(&about);
}

void stopServers(void) {
    for (int index = 0; index < serverCount; index++) {
        Server *server = &servers[index];
        if (server->kind == ServerWeb && server->isAlive && server->sessionName[0]) {
            X51Text headers = { 0 };
            x51AddFormat(&headers, "%sMcp-Session-Id: %s\r\n", x51TextOf(&server->headers), server->sessionName);
            X51HttpRequest request = { .method = "DELETE", .address = server->address, .headers = x51TextOf(&headers), .patience = 2000 };
            x51RequestHttp(&request);
            x51FreeText(&headers);
        }
        if (server->process > 0) { kill(-server->process, SIGKILL); waitpid(server->process, NULL, 0); }
        server->process = server->isAlive = 0;
    }
}

// MARK: - Using them

static void addContent(const X51Json *result, X51Text *output) {
    const X51Json *list = x51JsonMember(result, "content"), *other = x51JsonMember(result, "structuredContent");
    int count = 0;
    for (const X51Json *part = list ? list->first : NULL; part && count < 100; part = part->next, count++) {
        const char *kind = x51JsonTextOf(part, "type"), *text = x51JsonTextOf(part, "text"), *data = x51JsonTextOf(part, "data"), *place = x51JsonTextOf(part, "uri");
        const X51Json *resource = x51JsonMember(part, "resource");
        if (count) x51AddText(output, "\n");
        if (resource) { text = x51JsonTextOf(resource, "text"); place = x51JsonTextOf(resource, "uri"); }
        if (text) { size_t length = strlen(text); x51AddBytes(output, text, length < LONGEST_PART ? length : LONGEST_PART); }
        else if (data) x51AddFormat(output, "[%s: %s, %u bytes base64]", kind ? kind : "data", x51JsonTextOf(part, "mimeType") ? x51JsonTextOf(part, "mimeType") : "", (unsigned)strlen(data));
        else x51AddFormat(output, "[%s%s%.2000s]", kind && strcmp(kind, "resource_link") == 0 ? "resource link" : kind ? kind : "nothing", place ? ": " : "", place ? place : "");
    }
    if (!count && other) x51AddJson(output, other);
}

static int readResource(const X51Json *input, X51Text *output) {
    const char *name = x51JsonTextOf(input, "server"), *place = x51JsonTextOf(input, "uri");
    X51Text parameters = { 0 }, problem = { 0 };
    int number = 0;
    if (!name) return missing(output, "server");
    if (!place) return missing(output, "uri");
    while (number < serverCount && (strcmp(servers[number].name, name) != 0 || servers[number].problem)) number++;
    if (number == serverCount) { x51AddFormat(output, "invalid input: no connected MCP server named `%s`", name); return 1; }
    x51AddText(&parameters, "{\"uri\":"); x51AddJsonText(&parameters, place); x51AddText(&parameters, "}");
    X51Json *answer = ask(&servers[number], "resources/read", parameters.bytes, CALL_MILLISECONDS, &problem);
    const X51Json *list = x51JsonMember(x51JsonMember(answer, "result"), "contents"), *first = list ? list->first : NULL;
    const char *text = x51JsonTextOf(first, "text");
    if (!answer) x51AddText(output, x51TextOf(&problem));
    else if (!first) x51AddFormat(output, "resource not found: %s", place);
    else if (text) x51AddText(output, text);
    else x51AddFormat(output, "[binary resource %s, %s]", place, x51JsonTextOf(first, "mimeType") ? x51JsonTextOf(first, "mimeType") : "unknown type");
    x51FreeJson(answer);
    x51FreeText(&parameters);
    x51FreeText(&problem);
    return !first;
}

int callServerTool(int index, const X51Json *input, X51Text *output) {
    const ServerTool *tool = &serverTools[index];
    X51Text parameters = { 0 }, problem = { 0 };
    if (tool->server < 0) return readResource(input, output);
    x51AddText(&parameters, "{\"name\":"); x51AddJsonText(&parameters, tool->remoteName);
    x51AddText(&parameters, ",\"arguments\":"); x51AddJson(&parameters, input);
    x51AddText(&parameters, "}");
    if (parameters.length > LONGEST_ARGUMENTS) { x51FreeText(&parameters); x51AddText(output, "invalid input: arguments exceed 1 MB limit"); return 1; }
    X51Json *answer = ask(&servers[tool->server], "tools/call", parameters.bytes, CALL_MILLISECONDS, &problem);
    const X51Json *result = x51JsonMember(answer, "result"), *error = x51JsonMember(answer, "error");
    int hasFailed = !result || x51JsonIsTrue(result, "isError");
    if (result) addContent(result, output);
    else if (error) x51AddFormat(output, "%.512s", x51JsonTextOf(error, "message") ? x51JsonTextOf(error, "message") : "Unknown error");
    else x51AddFormat(output, "MCP error: %s", x51TextOf(&problem));
    x51FreeJson(answer);
    x51FreeText(&parameters);
    x51FreeText(&problem);
    return hasFailed;
}

static int firstLine(const char *text, int limit) {     // its length
    const char *place = text;
    for (int count = 0; *place && *place != '\n' && count < limit; count++) x51ReadLetter(&place);
    return (int)(place - text);
}

// The arguments of a prompt: <one that must be there> [one that need not].
static void addUsage(const X51Json *prompt, const char *before, X51Text *output) {
    const X51Json *list = x51JsonMember(prompt, "arguments");
    for (const X51Json *argument = list ? list->first : NULL; argument; argument = argument->next) {
        const char *name = x51JsonTextOf(argument, "name");
        if (name) x51AddFormat(output, "%s%s%s%s", before, x51JsonIsTrue(argument, "required") ? "<" : "[", name, x51JsonIsTrue(argument, "required") ? ">" : "]");
    }
}

void listServers(X51Text *output) {
    static const char *const kinds[] = { "stdio", "http", "sse" };
    if (!serverCount) x51AddText(output, "no MCP servers configured (add `mcpServers` to ~/.agentiloop/mcp.json or ./.mcp.json)\n");
    for (int index = 0; index < serverCount; index++) {
        const Server *server = &servers[index];
        if (server->problem) { x51AddFormat(output, "✗ %s: %s%s%s\n", server->name, server->title ? server->title : "", server->title ? ": " : "", server->problem); continue; }
        x51AddFormat(output, "● %s [%s] %s: %s (%d tools, %d resources)\n", server->name, kinds[server->kind], server->title, server->isAlive ? "connected" : "disconnected", server->toolCount, server->resourceCount);
        for (int number = 0; number < serverToolCount; number++) if (serverTools[number].server == index) x51AddFormat(output, "    %s  %.*s\n", serverTools[number].name, firstLine(serverTools[number].description, 80), serverTools[number].description);
        for (const X51Json *prompt = server->prompts ? server->prompts->first : NULL; prompt; prompt = prompt->next) {
            const char *name = x51JsonTextOf(prompt, "name"), *about = x51JsonTextOf(prompt, "description") ? x51JsonTextOf(prompt, "description") : "";
            if (!name || !isPlainName(name)) continue;
            x51AddFormat(output, "    /mcp__%s__%s", server->name, name);
            addUsage(prompt, " ", output);
            x51AddFormat(output, "  %.*s\n", firstLine(about, 60), about);
        }
    }
}

// The words after the command, for the arguments it has: name=value, or one after another, the last with all the rest.
static int addArguments(const X51Json *prompt, const char *words, X51Text *parameters, X51Text *problem) {
    const X51Json *list = x51JsonMember(prompt, "arguments");
    X51Text rest = { 0 };
    int count = 0, addedCount = 0, openCount = 0, capacity = 1;
    for (const X51Json *argument = list ? list->first : NULL; argument; argument = argument->next) capacity++;
    char **given = mustHave(calloc((size_t)capacity, sizeof *given));
    const X51Json **all = mustHave(calloc((size_t)capacity, sizeof *all)), **open = mustHave(calloc((size_t)capacity, sizeof *open));
    for (const X51Json *argument = list ? list->first : NULL; argument; argument = argument->next) if (x51JsonTextOf(argument, "name")) { all[count] = argument; given[count++] = NULL; }
    while (*(words += strspn(words, " \t\n"))) {
        size_t length = strcspn(words, " \t\n"), nameLength = strcspn(words, "= \t\n");
        int number = 0;
        while (number < count && (words[nameLength] != '=' || strlen(x51JsonTextOf(all[number], "name")) != nameLength || strncmp(words, x51JsonTextOf(all[number], "name"), nameLength) != 0)) number++;
        if (number < count) { free(given[number]); given[number] = mustHave(strndup(words + nameLength + 1, length - nameLength - 1)); }
        else x51AddFormat(&rest, "%s%.*s", rest.length ? " " : "", (int)length, words);
        words += length;
    }
    for (int number = 0; number < count; number++) if (!given[number]) open[openCount++] = all[number];
    const char *place = x51TextOf(&rest);
    for (int index = 0; index < openCount && *place; index++) {
        size_t length = index == openCount - 1 ? strlen(place) : strcspn(place, " ");
        for (int number = 0; number < count; number++) if (all[number] == open[index]) given[number] = mustHave(strndup(place, length));
        place += length;
        place += *place == ' ';
    }
    int isGood = 1;
    x51AddText(parameters, "{");
    for (int number = 0; number < count; number++) {
        const char *name = x51JsonTextOf(all[number], "name");
        if (given[number]) { x51AddText(parameters, addedCount++ ? "," : ""); x51AddJsonText(parameters, name); x51AddText(parameters, ":"); x51AddJsonText(parameters, given[number]); }
        else if (x51JsonIsTrue(all[number], "required") && isGood) { x51AddFormat(problem, "missing required argument `%s`. Usage:", name); addUsage(prompt, " ", problem); isGood = 0; }
        free(given[number]);
    }
    x51AddText(parameters, "}");
    x51FreeText(&rest);
    free(given); free(all); free(open);
    return isGood;
}

int askServerPrompt(const char *line, X51Text *text) {
    if (strncmp(line, "/mcp__", 6) != 0) return 0;
    size_t length = strcspn(line, " \t\n");
    for (int index = 0; index < serverCount; index++) for (const X51Json *prompt = servers[index].prompts ? servers[index].prompts->first : NULL; prompt; prompt = prompt->next) {
        char name[256];
        X51Text parameters = { 0 }, arguments = { 0 }, problem = { 0 };
        if (!x51JsonTextOf(prompt, "name")) continue;
        snprintf(name, sizeof name, "/mcp__%s__%s", servers[index].name, x51JsonTextOf(prompt, "name"));
        if (strlen(name) != length || strncmp(name, line, length) != 0) continue;
        X51Json *answer = NULL;
        int isAsked = addArguments(prompt, line + length, &arguments, &problem);
        if (isAsked) {
            x51AddText(&parameters, "{\"name\":"); x51AddJsonText(&parameters, x51JsonTextOf(prompt, "name"));
            x51AddFormat(&parameters, ",\"arguments\":%s}", arguments.bytes);
            answer = ask(&servers[index], "prompts/get", parameters.bytes, CALL_MILLISECONDS, &problem);
        }
        const X51Json *messages = x51JsonMember(x51JsonMember(answer, "result"), "messages");
        for (const X51Json *message = messages ? messages->first : NULL; message; message = message->next) {
            const X51Json *content = x51JsonMember(message, "content");
            if (!content) continue;
            if (text->length) x51AddText(text, "\n\n");
            if (content->kind == X51JsonText) x51AddText(text, content->text);
            else if (content->kind == X51JsonObject) x51AddText(text, x51JsonTextOf(content, "text") ? x51JsonTextOf(content, "text") : "");
            else for (const X51Json *part = content->first; part; part = part->next) if (x51JsonTextOf(part, "text")) x51AddFormat(text, "%s\n", x51JsonTextOf(part, "text"));
        }
        int isGood = text->length > 0;
        const char *refusal = x51JsonTextOf(x51JsonMember(answer, "error"), "message");
        if (!isGood && isAsked && (problem.length || refusal)) x51AddFormat(text, "MCP prompt failed: %s", problem.length ? problem.bytes : refusal);
        else if (!isGood) x51AddText(text, problem.length ? problem.bytes : "the MCP prompt returned no text");
        x51FreeJson(answer);
        x51FreeText(&parameters); x51FreeText(&arguments); x51FreeText(&problem);
        return isGood ? 1 : -1;
    }
    return 0;
}
