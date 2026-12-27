// list.sort((a, b) => a - b), or b - a, of numbers: what comes out is certain without calling anybody, as the sort is stable.
// So this goes by the numbers' digits. In front of js_array_sort (Tools/addjit.py).
typedef struct { uint64_t key; uint32_t from; } JitKey;

static bool jitSortNumbers(JSContext *ctx, ValueSlot *slots, size_t count, JSValueConst method)
{
    if (count < 48 || count >= UINT32_MAX || !JS_IsObject(method)) return false;
    JSValueConst one[2] = { JS_MKVAL(JS_TAG_INT, 2), JS_MKVAL(JS_TAG_INT, 1) };
    JSValue way;
    if (!jitDifference(method, one, &way)) return false;
    int isDown = JS_VALUE_GET_FLOAT64(way) < 0, isWhole = 1;
    for (size_t index = 0; index < count; index++) {
        int64_t tag = JS_VALUE_GET_TAG(slots[index].val);
        if (tag == JS_TAG_INT) continue;
        if (tag != JS_TAG_FLOAT64 || isnan(JS_VALUE_GET_FLOAT64(slots[index].val))) return false;
        isWhole = 0;
    }
    JitKey *keys = js_malloc_rt(ctx->rt, 2 * count * sizeof *keys), *others = keys + count;
    ValueSlot *sorted = keys ? js_malloc_rt(ctx->rt, count * sizeof *sorted) : NULL;
    if (!sorted) { js_free_rt(ctx->rt, keys); return false; }
    uint64_t same = ~(uint64_t)0, first = 0;            // the bits that all have alike
    for (size_t index = 0; index < count; index++) {
        const JSValue value = slots[index].val;
        uint64_t key;
        if (isWhole) key = (uint32_t)JS_VALUE_GET_INT(value) ^ 0x80000000u;
        else {
            double number = (JS_VALUE_GET_TAG(value) == JS_TAG_INT ? JS_VALUE_GET_INT(value) : JS_VALUE_GET_FLOAT64(value)) + 0.0;     // -0 is 0
            memcpy(&key, &number, 8);
            key = key >> 63 ? ~key : key | (uint64_t)1 << 63;
        }
        if (isDown) key = ~key;
        if (!index) first = key;
        same &= ~(key ^ first);
        keys[index] = (JitKey){ key, (uint32_t)index };
    }
    for (int shift = 0; shift < 64; shift += 8) {
        if ((same >> shift & 255) == 255) continue;
        uint32_t places[256] = { 0 }, place = 0;
        for (size_t index = 0; index < count; index++) places[keys[index].key >> shift & 255]++;
        for (int digit = 0; digit < 256; digit++) { uint32_t these = places[digit]; places[digit] = place; place += these; }
        for (size_t index = 0; index < count; index++) others[places[keys[index].key >> shift & 255]++] = keys[index];
        JitKey *before = keys; keys = others; others = before;
    }
    for (size_t index = 0; index < count; index++) sorted[index] = slots[keys[index].from];
    memcpy(slots, sorted, count * sizeof *sorted);
    js_free_rt(ctx->rt, sorted);
    js_free_rt(ctx->rt, keys < others ? keys : others);
    return true;
}
