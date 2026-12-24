// The colours of code, for the languages that are met most: a reader of words, strings, numbers
// and comments that a table tells what they look like. The colours are those of Xcode's dark theme.
#include <stdlib.h>
#include <string.h>
#include "Rows.h"

#define COLOR(rgb) { X51_COLOR(rgb), 0, 0 }
#define BOLD(rgb) { X51_COLOR(rgb), 0, X51_MARK_BOLD }
static const X51ScreenStyle plain = COLOR(0xDFDFE0), comment = COLOR(0x6C9C5A), keyword = BOLD(0xFF7AB2), string = COLOR(0xFC6A5D), number = COLOR(0xD9C97C),
    type = COLOR(0xD0A8FF), function = COLOR(0x67B7A4), import = BOLD(0xFFA14F), attribute = COLOR(0xFD8F3F), property = COLOR(0x4EB0CC);

enum {
    HashComments = 1, SlashComments = 2, DashComments = 4, SemicolonComments = 8, BlockComments = 0x10,
    SingleQuotes = 0x20, LongSingleQuotes = 0x40, Backquotes = 0x80, TripleQuotes = 0x100,     // single quotes: around one letter, or a whole string
    Directives = 0x200, CapitalTypes = 0x400, Decorators = 0x800, Dollars = 0x1000,            // #include; Names; @name; $name
    KeysBeforeColon = 0x2000, KeysBeforeEquals = 0x4000, Sections = 0x8000, Markup = 0x10000, AnyCase = 0x20000, Changes = 0x40000, HashInWords = 0x80000
};
typedef struct { const char *names; unsigned looks; const char *keywords, *types, *constants, *imports; } Language;     // lists with a blank before and after each word

#define C_WORDS " auto break case const continue default do else enum extern for goto if inline register restrict return sizeof static struct switch typedef union volatile while _Alignas _Alignof _Atomic _Generic _Noreturn _Static_assert _Thread_local "
#define C_TYPES " void char short int long float double signed unsigned bool _Bool size_t ssize_t ptrdiff_t intptr_t uintptr_t int8_t int16_t int32_t int64_t uint8_t uint16_t uint32_t uint64_t wchar_t FILE time_t pid_t off_t "
#define SCRIPT_WORDS " async await break case catch class const continue debugger default delete do else export extends finally for from function get if in instanceof let new of return set static super switch this throw try typeof var void while with yield "
static const Language languages[] = {
    { " c h ", SlashComments | BlockComments | SingleQuotes | Directives, C_WORDS, C_TYPES, " NULL true false ", " " },
    { " cpp c++ cc cxx hpp hh hxx objc objective-c objectivec obj-c m mm ino ", SlashComments | BlockComments | SingleQuotes | Directives | Decorators,
      C_WORDS " alignas alignof catch class concept consteval constexpr constinit const_cast co_await co_return co_yield decltype delete dynamic_cast explicit export final friend mutable namespace new noexcept operator override private protected public reinterpret_cast requires static_assert static_cast template this thread_local throw try typeid typename virtual self super ",
      C_TYPES " string vector map set unique_ptr shared_ptr string_view optional id BOOL NSString NSArray NSDictionary NSInteger ", " NULL nullptr true false nil YES NO ", " using " },
    { " swift ", SlashComments | BlockComments | TripleQuotes | CapitalTypes | Decorators | Directives,
      " actor any as associatedtype async await borrowing break case catch class consuming continue convenience default defer deinit didSet do dynamic else enum extension fallthrough fileprivate final for func get guard if in indirect infix init inout internal is isolated lazy let mutating nonisolated nonmutating open operator optional override postfix precedencegroup prefix private protocol public repeat required rethrows return self Self set some static struct subscript super switch throw throws try typealias unowned var weak where while willSet ", " ", " true false nil ", " import " },
    { " go golang ", SlashComments | BlockComments | SingleQuotes | Backquotes, " break case chan const continue default defer else fallthrough for func go goto if interface map range return select struct switch type var ",
      " bool byte complex64 complex128 error float32 float64 int int8 int16 int32 int64 rune string uint uint8 uint16 uint32 uint64 uintptr any ", " true false nil iota ", " import package " },
    { " rust rs ", SlashComments | BlockComments | SingleQuotes | CapitalTypes, " as async await break const continue crate dyn else enum extern fn for if impl in let loop match mod move mut pub ref return self Self static struct super trait type unsafe use where while macro_rules union ",
      " bool char f32 f64 i8 i16 i32 i64 i128 isize str u8 u16 u32 u64 u128 usize ", " true false ", " " },
    { " python py python3 pyi ", HashComments | LongSingleQuotes | TripleQuotes | Decorators, " and as assert async await break class continue def del elif else except finally for global if in is lambda match case nonlocal not or pass raise return self try while with yield ",
      " bool bytes complex dict float frozenset int list object set str tuple type Exception ValueError TypeError KeyError IndexError RuntimeError OSError ", " True False None ", " import from " },
    { " javascript js jsx mjs cjs node ", SlashComments | BlockComments | LongSingleQuotes | Backquotes, SCRIPT_WORDS, " Array Boolean Date Error Map Math Number Object Promise RegExp Set String Symbol JSON ", " true false null undefined NaN Infinity ", " import " },
    { " typescript ts tsx mts cts ", SlashComments | BlockComments | LongSingleQuotes | Backquotes | CapitalTypes | Decorators, SCRIPT_WORDS " abstract as declare enum implements interface infer is keyof namespace override private protected public readonly satisfies type ",
      " any bigint boolean never number object string symbol unknown ", " true false null undefined NaN Infinity ", " import " },
    { " java ", SlashComments | BlockComments | SingleQuotes | TripleQuotes | CapitalTypes | Decorators, " abstract assert break case catch class const continue default do else enum extends final finally for goto if implements instanceof interface native new permits private protected public record return sealed static strictfp super switch synchronized this throw throws transient try var volatile while yield ",
      " boolean byte char double float int long short void ", " true false null ", " import package " },
    { " kotlin kt kts ", SlashComments | BlockComments | SingleQuotes | TripleQuotes | CapitalTypes | Decorators, " abstract annotation as break by catch class companion const constructor continue crossinline data do else enum expect external final finally for fun if in infix init inline inner interface internal is lateinit noinline object open operator out override private protected public reified return sealed super suspend tailrec this throw try typealias val var vararg when where while ", " ", " true false null ", " import package " },
    { " csharp c# cs ", SlashComments | BlockComments | SingleQuotes | CapitalTypes | Directives, " abstract as async await base break case catch checked class const continue default delegate do else enum event explicit extern finally fixed for foreach get goto if implicit in init interface internal is lock namespace new operator out override params private protected public readonly record ref required return sealed set sizeof stackalloc static struct switch this throw try typeof unchecked unsafe var virtual volatile when where while yield ",
      " bool byte char decimal double dynamic float int long nint nuint object sbyte short string uint ulong ushort void ", " true false null ", " using " },
    { " scala dart php ", SlashComments | BlockComments | LongSingleQuotes | HashComments | CapitalTypes | Dollars, " abstract as async await break case catch class clone const continue def default do echo else elseif enum extends extension factory final finally fn for foreach function get given global if implements implicit in instanceof interface is late lazy match mixin namespace new object override part private protected public readonly required return sealed set static super switch this throw trait try type val var while with yield ",
      " array bool double dynamic float int num string void ", " true false null None ", " import use include require require_once package library " },
    { " sh bash zsh shell console fish ksh ", HashComments | LongSingleQuotes | Backquotes | Dollars, " if then else elif fi for while until do done case esac in function select time return break continue exit export local readonly declare typeset unset shift set trap eval exec alias ",
      " echo printf cd pwd read test source ls cat cp mv rm mkdir grep sed awk find sort head tail cut tr xargs chmod chown kill sleep touch ", " true false ", " " },
    { " ruby rb ", HashComments | LongSingleQuotes | CapitalTypes | Decorators, " alias and begin break case class def defined? do else elsif end ensure for if in module next not or redo rescue retry return self super then undef unless until when while yield attr_accessor attr_reader attr_writer private protected public raise ", " ", " true false nil ", " require require_relative include extend " },
    { " perl pl pm r ", HashComments | LongSingleQuotes | Dollars, " and break chomp die do each else elsif eq for foreach function if in last local my ne next no not or our print push repeat return shift sub unless until while ", " ", " TRUE FALSE NULL NA undef ", " use require package library " },
    { " lua ", DashComments | LongSingleQuotes, " and break do else elseif end for function goto if in local not or repeat return self then until while ", " string table math io os coroutine ", " true false nil ", " require " },
    { " haskell hs elm ", DashComments | SingleQuotes | CapitalTypes, " case class data deriving do else family forall foreign if in infix infixl infixr instance let mdo module newtype of proc qualified rec then type where ", " ", " True False Nothing ", " import " },
    { " zig ", SlashComments | SingleQuotes | CapitalTypes | Decorators, " align allowzero and asm async await break catch comptime const continue defer else enum errdefer error export extern fn for if inline noalias nosuspend or orelse packed pub resume return struct suspend switch test threadlocal try union unreachable usingnamespace var volatile while ",
      " anyerror anyframe anytype bool f16 f32 f64 f128 i8 i16 i32 i64 i128 isize noreturn type u1 u8 u16 u32 u64 u128 usize void ", " true false null undefined ", " " },
    { " elixir ex exs ", HashComments | LongSingleQuotes | TripleQuotes | CapitalTypes | Decorators, " after and case catch cond def defimpl defmacro defmodule defp defprotocol defstruct do else end fn for if in not or quote raise receive rescue try unless unquote when with ", " ", " true false nil ", " alias import require use " },
    { " sql mysql postgresql postgres sqlite ", DashComments | BlockComments | LongSingleQuotes | AnyCase, " add all alter and as asc begin between by cascade case check column commit constraint create cross database default delete desc distinct drop else end exists foreign from full grant group having if in index inner insert into is join key left like limit not offset on or order outer primary references right rollback select set table then transaction trigger union unique update using values view when where with ",
      " bigint blob boolean char date datetime decimal double float int integer json numeric real serial smallint text time timestamp uuid varchar ", " null true false ", " " },
    { " json jsonc json5 ", SlashComments | BlockComments | KeysBeforeColon, " ", " ", " true false null ", " " },
    { " yaml yml ", HashComments | LongSingleQuotes | KeysBeforeColon, " ", " ", " true false null yes no on off ", " " },
    { " toml ini cfg conf properties env dotenv ", HashComments | SemicolonComments | LongSingleQuotes | TripleQuotes | KeysBeforeEquals | Sections, " ", " ", " true false ", " " },
    { " css scss less sass ", SlashComments | BlockComments | LongSingleQuotes | KeysBeforeColon | Decorators, " important ", " ", " inherit initial unset none auto ", " " },
    { " html htm xml svg xhtml plist vue xsl ", Markup, " ", " ", " ", " " },
    { " make makefile mk dockerfile docker cmake ", HashComments | LongSingleQuotes | Dollars, " ifeq ifneq ifdef ifndef else endif define endef override export FROM RUN CMD LABEL EXPOSE ENV ADD COPY ENTRYPOINT VOLUME USER WORKDIR ARG ONBUILD SHELL AS if elseif endif foreach endforeach function endfunction set ", " ", " ", " include " },
    { " asm s nasm gas armasm ", SemicolonComments | SlashComments | BlockComments | HashComments | LongSingleQuotes, " ", " ", " ", " " },
    { " lisp clojure clj scheme scm elisp el racket ", SemicolonComments | HashInWords, " def defn defmacro defun defvar define lambda let let* letrec if cond case when unless do loop recur fn set! progn begin quote and or not ", " ", " nil true false t ", " ns require import " },
    { " powershell ps1 psm1 pwsh ", HashComments | LongSingleQuotes | Dollars | AnyCase, " begin break catch class continue data do dynamicparam else elseif end enum exit filter finally for foreach from function if in param process return switch throw trap try until using while ", " ", " ", " " },
    { " groovy gradle solidity sol ", SlashComments | BlockComments | LongSingleQuotes | TripleQuotes | CapitalTypes | Decorators, " abstract as assert break case catch class constructor continue contract def default do else emit enum event extends final finally for function if implements in instanceof interface is mapping memory modifier new payable pragma private public pure require return returns static storage struct super switch this throw throws trait try var view while ",
      " address bool boolean byte bytes bytes32 char double float int int256 long short string uint uint256 void ", " true false null ", " import package " },
    { " graphql gql ", HashComments | TripleQuotes | CapitalTypes | Decorators | Dollars, " directive enum extend fragment implements input interface mutation on query scalar schema subscription type union ", " Boolean Float ID Int String ", " true false null ", " " },
    { " terraform tf hcl nix ", HashComments | SlashComments | BlockComments | KeysBeforeEquals, " assert data else for if in inherit let locals module output provider rec resource then variable with ", " bool list map number object set string ", " true false null ", " import " },
    { " awk gawk ", HashComments | Dollars, " BEGIN END break continue delete do else exit for function getline if in next print printf return while ", " ", " ", " " },
    { " tcl nginx ", HashComments | Dollars, " break catch continue else elseif error eval expr for foreach global if incr proc puts return set switch upvar while server location listen root proxy_pass upstream events http ", " ", " on off ", " package source include " },
    { " julia jl ", HashComments | TripleQuotes | CapitalTypes | Decorators, " abstract baremodule begin break catch const continue do else elseif end export finally for function global if in isa let local macro module mutable primitive quote return struct try type where while ", " Any Bool Char Dict Float32 Float64 Int Int32 Int64 String Vector ", " true false nothing missing ", " import using " },
    { " glsl vert frag wgsl metal hlsl ", SlashComments | BlockComments | Directives, " break case const continue default discard do else flat for highp if in inout layout lowp mediump out precision return smooth struct switch uniform varying attribute while ", " bool float int ivec2 ivec3 ivec4 mat2 mat3 mat4 sampler2D sampler3D samplerCube uint vec2 vec3 vec4 void ", " true false ", " " },
    { " verilog v systemverilog sv ", SlashComments | BlockComments, " always always_comb always_ff assign begin case default else end endcase endfunction endmodule for function generate if initial module negedge or parameter posedge task ", " bit genvar inout input integer logic output reg wire ", " ", " import " },
    { " proto protobuf ", SlashComments | BlockComments | KeysBeforeEquals, " enum extend extensions message oneof option optional repeated required reserved returns rpc service stream syntax ", " bool bytes double fixed32 fixed64 float int32 int64 map sint32 sint64 string uint32 uint64 ", " true false ", " import package " },
    { " pascal pas delphi ", SlashComments | LongSingleQuotes | AnyCase, " and array as begin case class const constructor destructor div do downto else end except finally for function if implementation in inherited interface is mod not of or procedure program property raise record repeat set then to try type unit until var while with xor ", " boolean byte char double integer real string word ", " true false nil ", " uses " },
    { " applescript osascript ", DashComments | AnyCase, " and as considering contains else end every exit first from get if ignoring in is it last me my not of on or repeat return script set tell the then times to try until where while with without ", " alias date file integer list real record string text ", " true false missing value ", " use " },
    { " vhdl ada adb ads ", DashComments | AnyCase, " all and architecture array begin body case component constant declare downto else elsif end entity exit for function generate if in is loop map not of or others out package port procedure process record return signal subtype then to type variable when while with ", " bit boolean integer natural positive std_logic std_logic_vector string ", " true false null ", " library use " },
    { " diff patch ", Changes, " ", " ", " ", " " },
    { " text txt plain plaintext ", 0, " ", " ", " ", " " }
};

static int isListed(const char *list, const char *word, size_t length, int anyCase) {
    char wanted[48];
    if (!length || length > sizeof wanted - 3) return 0;
    wanted[0] = ' ';
    for (size_t index = 0; index < length; index++) wanted[index + 1] = anyCase && word[index] >= 'A' && word[index] <= 'Z' ? (char)(word[index] + 32) : word[index];
    wanted[length + 1] = ' ';
    wanted[length + 2] = 0;
    return strstr(list, wanted) != NULL;
}

static int isDigit(char character) { return character >= '0' && character <= '9'; }
static int isWordStart(char character) { return (character | 32) >= 'a' ? (character | 32) <= 'z' || (character & 0x80) : character == '_'; }
static int isWordPart(char character) { return isWordStart(character) || character == '_' || isDigit(character); }

typedef struct { Rows *rows; Row *row; } Painter;
static void paint(Painter *painter, const char *text, size_t length, X51ScreenStyle style) {       // over as many lines as it has
    for (;;) {
        size_t part = 0;
        while (part < length && text[part] != '\n') part++;
        addSpan(painter->row, text, part, style, 0);
        if (part == length) return;
        painter->row = addRow(painter->rows);
        text += part + 1;
        length -= part + 1;
    }
}

// The end of a string that begins at `place`; one of a single line ends with it at the latest.
static const char *endOfString(const char *place, char quote, int isLong) {
    if (isLong) {
        const char three[] = { quote, quote, quote, 0 }, *end = strstr(place + 3, three);
        return end ? end + 3 : place + strlen(place);
    }
    for (place++; *place && *place != quote && (*place != '\n' || quote == '`'); place++) if (*place == '\\' && place[1]) place++;
    return *place == quote ? place + 1 : place;
}

static void paintMarkup(Painter *painter, const char *place) {
    while (*place) {
        const char *end;
        if (strncmp(place, "<!--", 4) == 0) { end = strstr(place, "-->"); end = end ? end + 3 : place + strlen(place); paint(painter, place, (size_t)(end - place), comment); place = end; continue; }
        if (*place != '<' || !(isWordStart(place[1]) || strchr("/!?", place[1] ? place[1] : ' '))) { end = place + 1; while (*end && *end != '<') end++; paint(painter, place, (size_t)(end - place), plain); place = end; continue; }
        for (end = place + 1; *end && !strchr(" \n>", *end); end++) {}
        paint(painter, place, (size_t)(end - place), property);
        for (place = end; *place && *place != '>'; place = end) {
            end = place + 1;
            if (*place == '"' || *place == '\'') { while (*end && *end != *place) end++; if (*end) end++; paint(painter, place, (size_t)(end - place), string); }
            else if (isWordStart(*place)) { while (isWordPart(*end) || *end == '-' || *end == ':') end++; paint(painter, place, (size_t)(end - place), attribute); }
            else paint(painter, place, 1, *place == '/' ? property : plain);
        }
        if (*place) paint(painter, place++, 1, property);
    }
}

static void paintChanges(Painter *painter, const char *place) {
    while (*place) {
        size_t length = strcspn(place, "\n");
        X51ScreenStyle style = strncmp(place, "+++", 3) == 0 || strncmp(place, "---", 3) == 0 || strncmp(place, "diff ", 5) == 0 ? keyword : *place == '+' ? comment : *place == '-' ? string : *place == '@' ? type : plain;
        length += place[length] == '\n';
        paint(painter, place, length, style);
        place += length;
    }
}

// Whether what ends at `end` is the name of a value: the sign comes after it, and nothing but dashes before it in its line.
static int isKey(const Language *language, const char *code, const char *start, const char *end) {
    const char *after = end;
    while (*after == ' ') after++;
    if (language->looks & KeysBeforeColon && *after == ':') {
        if (after[1] && !strchr(" \n\"[{", after[1]) && *start != '"' && !isDigit(after[1]) && after[1] != '#') return 0;
        return 1;
    }
    if (!(language->looks & KeysBeforeEquals) || *after != '=') return 0;
    while (start > code && start[-1] != '\n') if (!strchr(" .\"", *--start) && !isWordPart(*start) && *start != '-') return 0;
    return 1;
}

static void paintCode(Painter *painter, const Language *language, const char *code) {
    const unsigned looks = language->looks;
    int isDefined = 0;          // the word before says that this one is a name of a function
    for (const char *place = code, *end; *place; place = end) {
        int isLineStart = 1;
        for (const char *before = place; before > code && before[-1] != '\n'; before--) if (before[-1] != ' ') { isLineStart = 0; break; }
        end = place + 1;
        X51ScreenStyle style = plain;
        int isWordBefore = place > code && (isWordPart(place[-1]) || place[-1] == '$');
        if ((looks & HashComments && *place == '#' && (place == code || strchr(" \n;", place[-1]))) || (looks & SlashComments && strncmp(place, "//", 2) == 0) || (looks & DashComments && strncmp(place, "--", 2) == 0)
            || (looks & SemicolonComments && *place == ';')) { while (*end && *end != '\n') end++; style = comment; }
        else if (looks & BlockComments && strncmp(place, "/*", 2) == 0) { end = strstr(place + 2, "*/"); end = end ? end + 2 : place + strlen(place); style = comment; }
        else if (looks & Directives && *place == '#' && isLineStart) {
            while (*end == ' ') end++;
            const char *name = end;
            while (isWordPart(*end)) end++;
            int includes = strncmp(name, "include", 7) == 0 || strncmp(name, "import", 6) == 0;
            if (includes && *end == ' ') { while (*end && *end != '\n') end++; }
            style = import;
        } else if (looks & Sections && *place == '[' && isLineStart) { while (*end && *end != '\n' && *end != '#') end++; style = keyword; }
        else if (*place == '"' || (*place == '\'' && looks & LongSingleQuotes) || (*place == '`' && looks & Backquotes)) {
            int isLong = looks & TripleQuotes && place[1] == *place && place[2] == *place;
            end = endOfString(place, *place, isLong);
            style = isKey(language, code, place, end) ? property : string;
        } else if (*place == '\'' && looks & SingleQuotes && !isWordBefore) {        // 'x', but not Rust's 'name
            const char *close = place[1] == '\\' && place[2] ? strchr(place + 3, '\'') : place[1] ? strchr(place + 1 + (place[1] == '\''), '\'') : NULL;
            if (close && close - place <= 12 && (place[1] == '\\' || close - place <= 5) && !memchr(place, '\n', (size_t)(close - place)) && !memchr(place, ' ', place[1] == ' ' ? 0 : (size_t)(close - place))) { end = close + 1; style = string; }
        } else if (isDigit(*place) && !isWordBefore) {
            while (isWordPart(*end) || (*end == '.' && isDigit(end[1])) || ((*end == '+' || *end == '-') && (end[-1] | 32) == 'e' && place[1] != 'x')) end++;
            style = isKey(language, code, place, end) ? property : number;
        } else if (looks & Decorators && *place == '@' && isWordStart(place[1])) { while (isWordPart(*end) || (*end == '.' && isWordStart(end[1]))) end++; style = attribute; }
        else if (looks & Dollars && *place == '$') {
            if (*end == '{') { while (*end && *end != '}' && *end != '\n') end++; if (*end == '}') end++; } else if (isWordStart(*end)) while (isWordPart(*end)) end++; else if (*end && strchr("?#@*!$0123456789", *end)) end++;
            style = property;
        } else if (isWordStart(*place)) {
            while (isWordPart(*end) || (looks & (KeysBeforeColon | KeysBeforeEquals | HashInWords) && *end && strchr("-.!?*", *end) && (isWordPart(end[1]) || looks & HashInWords))) end++;
            size_t length = (size_t)(end - place);
            const char *after = end;
            while (*after == ' ') after++;
            int anyCase = (looks & AnyCase) != 0, wasDefined = isDefined, isMember = place > code && place[-1] == '.';
            isDefined = 0;
            if (isKey(language, code, place, end)) style = property;
            else if (!isMember && isListed(language->imports, place, length, anyCase)) style = import;
            else if (!isMember && isListed(language->keywords, place, length, anyCase)) { style = keyword; isDefined = isListed(" fn func fun def function sub defn defun ", place, length, 0); }
            else if (wasDefined) style = function;
            else if (isListed(language->constants, place, length, anyCase)) style = number;
            else if (isListed(language->types, place, length, anyCase)) style = type;
            else if (*after == '(' && !(looks & CapitalTypes && *place >= 'A' && *place <= 'Z')) style = function;
            else if (looks & CapitalTypes && *place >= 'A' && *place <= 'Z') style = type;
        } else while (*end && !strchr("#/-;\"'`[@$\n", *end) && !isWordPart(*end)) end++;
        paint(painter, place, (size_t)(end - place), style);
    }
}

int addCode(Rows *rows, const char *code, const char *name) {
    const Language *language = NULL;
    X51Text text = { 0 };
    size_t length;
    while (*name == '.' || *name == ' ') name++;
    length = strcspn(name, " ,{");
    for (size_t index = 0; index < sizeof languages / sizeof languages[0] && !language; index++) if (isListed(languages[index].names, name, length, 1)) language = &languages[index];
    if (!language) return 0;
    for (; *code; code++) { if (*code == '\t') x51AddText(&text, "    "); else if (*code != '\r') x51AddBytes(&text, code, 1); }
    if (text.length && text.bytes[text.length - 1] == '\n') text.bytes[--text.length] = 0;
    Painter painter = { rows, addRow(rows) };
    if (language->looks & Markup) paintMarkup(&painter, x51TextOf(&text)); else if (language->looks & Changes) paintChanges(&painter, x51TextOf(&text)); else paintCode(&painter, language, x51TextOf(&text));
    x51FreeText(&text);
    return 1;
}
