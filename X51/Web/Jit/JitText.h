// text.replace(/pattern/g, ...) with a regular expression as QuickJS makes them, which nobody has changed: straight from match to
// match, where the language's own way makes an object for each. In front of js_regexp_Symbol_replace (Tools/addjit.py).

// Whether its exec is QuickJS's, and it has nothing else of its own. Asks nobody.
static JSRegExp *jitUsualExpression(JSContext *ctx, JSValueConst value)
{
    JSObject *p = JS_VALUE_GET_OBJ(value), *usual = JS_VALUE_GET_OBJ(ctx->class_proto[JS_CLASS_REGEXP]);
    JSProperty *property;
    if (p->class_id != JS_CLASS_REGEXP || p->shape->prop_count != 1 || p->shape->proto != usual || JS_VALUE_GET_TAG(p->prop[0].u.value) != JS_TAG_INT) return NULL;
    const JSShapeProperty *found = find_own_property(&property, usual, JS_ATOM_exec);
    if (!found || found->flags & JS_PROP_TMASK || !JS_IsCFunction(ctx, property->u.value, js_regexp_exec, 0)) return NULL;
    return &p->u.regexp;
}

// What `with` says for this match, $1 and its like filled in: as js_string___GetSubstitution does it without names.
static void jitSubstitute(StringBuffer *b, JSString *text, JSString *with, uint8_t **capture, int captureCount, const uint8_t *start, int shift)
{
    int at = 0, length = with->len, from = (int)((capture[0] - start) >> shift), to = (int)((capture[1] - start) >> shift);
    for (;;) {
        int dollar = string_indexof_char(with, '$', at), next, sign;
        if (dollar < 0 || dollar + 1 >= length) break;
        string_buffer_concat(b, with, (uint32_t)at, (uint32_t)dollar);
        next = dollar + 2;
        sign = string_get(with, dollar + 1);
        if (sign == '$') string_buffer_putc8(b, '$');
        else if (sign == '&') string_buffer_concat(b, text, (uint32_t)from, (uint32_t)to);
        else if (sign == '`') string_buffer_concat(b, text, 0, (uint32_t)from);
        else if (sign == '\'') string_buffer_concat(b, text, (uint32_t)to, text->len);
        else {
            int number = sign >= '0' && sign <= '9' ? sign - '0' : 0;
            if (sign >= '0' && sign <= '9' && next < length) {
                int more = string_get(with, next);
                if (more >= '0' && more <= '9' && number * 10 + more - '0' >= 1 && number * 10 + more - '0' < captureCount) { number = number * 10 + more - '0'; next++; }
            }
            if (number >= 1 && number < captureCount) {
                uint8_t **one = &capture[2 * number];
                if (one[0] && one[1]) string_buffer_concat(b, text, (uint32_t)((one[0] - start) >> shift), (uint32_t)((one[1] - start) >> shift));
            } else string_buffer_concat(b, with, (uint32_t)dollar, (uint32_t)next);
        }
        at = next;
    }
    string_buffer_concat(b, with, (uint32_t)at, (uint32_t)length);
}

// JS_UNINITIALIZED: this is not for here, and nothing has been done.
#define MOST_CAPTURES 20
static JSValue jitReplace(JSContext *ctx, JSValueConst expression, JSValueConst whole, JSValueConst function, JSString *with, int isGlobal, int isUnicode)
{
    JSRegExp *re = jitUsualExpression(ctx, expression);
    if (!re) return JS_UNINITIALIZED;
    JSString *text = JS_VALUE_GET_STRING(whole), *code = re->bytecode;
    uint8_t *program = str8(code), *capture[2 * MOST_CAPTURES + 64], *start = str8(text);
    int flags = lre_get_flags(program), count = lre_get_capture_count(program), shift = text->is_wide_char, last = 0, done = 0, status;
    if (flags & (LRE_FLAG_STICKY | LRE_FLAG_INDICES) || lre_get_groupnames(program) || count > MOST_CAPTURES || lre_get_alloc_count(program) > (int)countof(capture) || !(flags & LRE_FLAG_GLOBAL) != !isGlobal) return JS_UNINITIALIZED;
    StringBuffer buffer, *b = &buffer;
    if (string_buffer_init2(ctx, b, isGlobal ? text->len : 0, shift)) return JS_EXCEPTION;
    JS_REF_COUNT_INC(code);         // whoever is called may give it another
    for (;;) {
        status = last > text->len ? 0 : lre_exec(capture, program, start, last, text->len, shift, ctx);
        if (status != 1) break;
        int from = (int)((capture[0] - start) >> shift), to = (int)((capture[1] - start) >> shift);
        string_buffer_concat(b, text, (uint32_t)done, (uint32_t)from);
        if (with) jitSubstitute(b, text, with, capture, count, start, shift);
        else {
            JSValue given[MOST_CAPTURES + 2], result = JS_UNDEFINED;
            int made = 0;
            for (; made < count; made++) {
                uint8_t **one = &capture[2 * made];
                given[made] = one[0] && one[1] ? js_sub_string(ctx, text, (int)((one[0] - start) >> shift), (int)((one[1] - start) >> shift)) : JS_UNDEFINED;
                if (JS_IsException(given[made])) { result = JS_EXCEPTION; break; }
            }
            if (!JS_IsException(result)) {
                given[count] = js_int32(from);
                given[count + 1] = unsafe_unconst(whole);
                result = JS_ToStringFree(ctx, JS_Call(ctx, function, JS_UNDEFINED, count + 2, vc(given)));
            }
            while (made) JS_FreeValue(ctx, given[--made]);
            if (JS_IsException(result)) goto failed;
            string_buffer_concat_value_free(b, result);
        }
        done = to;
        if (!isGlobal) break;
        last = to > from ? to : (int)string_advance_index(text, to, isUnicode);
    }
    if (status < 0) {
        if (status == LRE_RET_TIMEOUT) JS_ThrowInterrupted(ctx); else if (status == LRE_RET_MEMORY_ERROR) JS_ThrowOutOfMemory(ctx); else JS_ThrowInternalError(ctx, "corrupted bytecode in regexp execution");
        goto failed;
    }
    js_free_string(ctx->rt, code);
    string_buffer_concat(b, text, (uint32_t)done, text->len);
    return string_buffer_end(b);
failed:
    js_free_string(ctx->rt, code);
    string_buffer_free(b);
    return JS_EXCEPTION;
}
