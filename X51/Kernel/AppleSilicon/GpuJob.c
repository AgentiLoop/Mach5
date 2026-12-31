// What a drawing looks like to the firmware of the M1's graphics chip: two pieces of work, one that sorts shapes into tiles
// and one that makes the pixels, each with a list of steps. What the numbers are is from m1n1's experiments with it (1.6.1,
// agx/render.py, MIT licence, The Asahi Linux Contributors); of many only that they work is known.
#include "GpuJob.h"

void *memcpy(void *destination, const void *source, size_t count);

#define CLUSTERS                8u
#define TILE                    32u             // pixels each way
#define LARGE_TILES             4u              // of the picture, each way
#define TILE_BLOCKS             8u
#define FIXED(address, bits)    ((address) | (uint64_t)(bits) << 48)
#define SEEN(type, base, field) ((base) + __builtin_offsetof(type, field))
enum { StepWait = 0x01, StepTime = 0x19, StepEnd = 0x18, StepShapes = 0x22, StepShapesEnd = 0x23, StepPixels = 0x24, StepPixelsEnd = 0x25 };

typedef struct { uint32_t across, down, all, largeAcross, largeDown, regionWords; } Tiles;

static Tiles tilesOf(const GpuPicture *picture) {
    Tiles tiles = { .across = (picture->width + TILE - 1) / TILE, .down = (picture->height + TILE - 1) / TILE };
    tiles.all = tiles.across * tiles.down;
    tiles.largeAcross = ((tiles.across + LARGE_TILES - 1) / LARGE_TILES + 3) & ~3u;
    tiles.largeDown = ((tiles.down + LARGE_TILES - 1) / LARGE_TILES + 3) & ~3u;
    tiles.regionWords = (5 * tiles.largeAcross * tiles.largeDown + 3) / 4;
    return tiles;
}

static uint32_t powerOfTwo(uint32_t value) { uint32_t power = TILE; while (power < value) power *= 2; return power; }

uint32_t gpuPieceBytes(const GpuPicture *picture, uint32_t piece) {
    uint32_t tileBytes = 4 * tilesOf(picture).regionWords * LARGE_TILES * LARGE_TILES;
    switch (piece) {
    case GpuPieceDescription: return sizeof(GpuBufferThing);
    case GpuPieceDescriptionMore: return 0x80;
    case GpuPieceWait: return sizeof(GpuWorkCommandBarrier);
    case GpuPieceBegin: return sizeof(GpuWorkCommandInitBM);
    case GpuPiecePixels: return sizeof(GpuWorkCommand3D);
    case GpuPieceShapes: return sizeof(GpuWorkCommandTA);
    case GpuPiecePixelsSteps: case GpuPieceShapesSteps: return 0x1000;
    case GpuPieceTimes: case GpuPieceUserTimes: return 32;
    case GpuPieceTiles: return tileBytes;
    case GpuPieceHeap: return 0x200;
    case GpuPieceAside: return 0x20000;
    case GpuPieceSettle1: return 0x540 * CLUSTERS;
    case GpuPieceSettle2: return 0x280 * CLUSTERS;
    case GpuPieceSettle3: return 0x20 * CLUSTERS;
    case GpuPieceSamplers: return 0x4000;
    case GpuPieceTiles1: return tileBytes * CLUSTERS;
    case GpuPieceTiles2: return 4 * CLUSTERS;
    case GpuPieceTiles3: return 0xC80;
    case GpuPieceTiles4: return 0x280 * CLUSTERS;
    case GpuPieceTiles5: return 0x30 * CLUSTERS;
    case GpuPieceDepth: return picture->depth ? powerOfTwo(picture->width) * powerOfTwo(picture->height) / 32 : 0;
    case GpuPieceStencil: return picture->stencil ? powerOfTwo(picture->width) * powerOfTwo(picture->height) / 32 : 0;
    default: return 0;
    }
}

uint32_t gpuClustersBytes(const GpuPicture *picture) {
    Tiles tiles = tilesOf(picture);
    return 8 * tiles.largeAcross * LARGE_TILES * tiles.largeDown * LARGE_TILES * CLUSTERS;
}

// Both pieces of work note when they begin and end; `times`: where, in that work.
static uint8_t *addTime(uint8_t *place, int isStart, uint64_t queue, uint32_t identifier, uint64_t own, uint64_t pointers, uint64_t userPointers, uint64_t unknown) {
    *(GpuTimestampCmd *)place = (GpuTimestampCmd){ .magic = StepTime, .unk_3 = isStart ? 0x80 : 0, .ts0_addr = own, .ts_pointers_addr = pointers, .unk_addr = 0xDEADBEEF,
        .cmdqueue_ptr = queue, .user_ts_pointers_addr = userPointers, .unk_ts_addr = unknown, .uuid = identifier };
    return place + sizeof(GpuTimestampCmd);
}
static uint8_t *addWait(uint8_t *place, int forShapes) {
    *(GpuWaitForInterruptCmd *)place = (GpuWaitForInterruptCmd){ .magic = StepWait, .unk_1 = (uint8_t)forShapes, .unk_2 = (uint8_t)!forShapes };
    return place + sizeof(GpuWaitForInterruptCmd);
}
static uint32_t endSteps(uint8_t *steps, uint8_t *place) {
    *(GpuEndCmd *)place = (GpuEndCmd){ .magic = StepEnd, .flags = 0x40 };
    return (uint32_t)(place - steps) + sizeof(GpuEndCmd);
}

enum { ShapesIdentifier = 2, PixelsIdentifier = 3, Encoder = 1 };

static void makePixels(const GpuJob *job, const GpuRenderer *renderer, const GpuPicture *picture, const Tiles *tiles) {
    const uint64_t *seen = job->seen;
    GpuWorkCommand3D *work = job->here[GpuPiecePixels];
    uint64_t own = seen[GpuPiecePixels];
    uint32_t tileSettings = picture->tileSettings, tileCounts = (tiles->down - 1) << 12 | (tiles->across - 1), drawSettings = 0x10280;
    uint64_t pixels = (picture->width - 1) | (uint64_t)(picture->height - 1) << 15;
    GpuAuxFBInfo aside = { .unk1 = 0xC000, .width = picture->width, .height = picture->height, .unk3 = 0x100000 };

    work->magic = 1;
    work->context_id = renderer->context;
    work->microsequence_ptr = seen[GpuPiecePixelsSteps];
    work->event_control_addr = renderer->control;
    work->buffer_mgr_addr = renderer->manager;
    work->buf_thing_addr = seen[GpuPieceDescription];
    work->unk_emptybuf_addr = renderer->nothing;
    work->tvb_tilemap = seen[GpuPieceTiles];
    work->unk_40 = picture->sampleSettings;
    work->unk_48 = picture->samples;
    work->tile_blocks_y = (uint16_t)tiles->largeDown;
    work->tile_blocks_x = (uint16_t)tiles->largeAcross;
    work->merge_upper_x = picture->mergeX;
    work->merge_upper_y = picture->mergeY;
    work->tile_count = tiles->all;

    GpuStart3DStruct2 *draw = &work->struct_2;
    draw->unk_0 = tileSettings;
    draw->clear_pipeline = (GpuStart3DClearPipelineBinding){ picture->beginNeeds, picture->begin | 4 };
    draw->unk_18 = picture->sampleSettings;
    draw->scissor_array = picture->scissors;
    draw->depth_bias_array = picture->depthBiases;
    draw->aux_fb = aside;
    draw->depth_dimensions = pixels;
    draw->visibility_result_buffer = picture->counts;
    draw->depth_flags = picture->depthSettings;
    draw->depth_buffer_ptr1 = draw->depth_buffer_ptr2 = picture->depth;
    draw->stencil_buffer_ptr1 = draw->stencil_buffer_ptr2 = picture->stencil;
    draw->depth_aux_buffer_ptr1 = draw->depth_aux_buffer_ptr2 = seen[GpuPieceDepth];
    draw->stencil_aux_buffer_ptr1 = draw->stencil_aux_buffer_ptr2 = seen[GpuPieceStencil];
    draw->tvb_tilemap = seen[GpuPieceTiles];
    draw->tvb_heapmeta_addr = draw->tvb_heapmeta_addr2 = seen[GpuPieceHeap];
    draw->unk_e8 = (uint64_t)tiles->regionWords << 24;
    draw->unk_f8 = drawSettings;
    draw->aux_fb_ptr = seen[GpuPieceAside];
    draw->pipeline_base = renderer->programs;
    draw->unk_140 = 0x8C60;
    draw->unk_158 = 0x1C;

    GpuStart3DStruct1 *store = &work->struct_1;
    store->store_pipeline_bind = picture->endNeeds;
    store->store_pipeline_addr = picture->end | 4;
    store->merge_upper_x = picture->mergeX;
    store->merge_upper_y = picture->mergeY;
    store->tile_blocks_y = (uint16_t)tiles->largeDown;
    store->tile_blocks_x = (uint16_t)tiles->largeAcross;
    store->tile_counts = tileCounts;
    store->unk_2c = TILE_BLOCKS;
    store->depth_clear_val1 = picture->depthClear;
    store->stencil_clear_val1 = (uint8_t)picture->stencilClear;
    store->unk_35 = 7;
    store->unk_3c = 1;

    GpuStart3DStruct3 *again = &work->struct_3;     // if it has to stop in the middle and go on
    again->depth_bias_array.ptr = picture->depthBiases;
    again->scissor_array.ptr = picture->scissors;
    again->visibility_result_buffer = picture->counts;
    again->unk_reload_pipeline = again->reload_pipeline = (GpuStart3DClearPipelineBinding){ picture->resumeNeeds, picture->resume | 4 };
    again->depth_flags = picture->depthSettings | 0x44;
    again->unk_290 = 0x4040404;
    again->depth_buffer_ptr1 = again->depth_buffer_ptr2 = again->depth_buffer_ptr3 = picture->depth;
    again->depth_aux_buffer_ptr = seen[GpuPieceDepth];
    again->stencil_buffer_ptr1 = again->stencil_buffer_ptr2 = again->stencil_buffer_ptr3 = picture->stencil;
    again->stencil_aux_buffer_ptr = seen[GpuPieceStencil];
    again->aux_fb_unk0 = TILE_BLOCKS;
    again->aux_fb = aside;
    again->unk_partial_store_pipeline.pipeline_bind = again->partial_store_pipeline.pipeline_bind = picture->pauseNeeds;
    again->unk_partial_store_pipeline.address = again->partial_store_pipeline.address = picture->pause | 4;
    again->depth_clear_val2 = picture->depthClear;
    again->stencil_clear_val2 = (uint8_t)picture->stencilClear;
    again->unk_375 = 3;
    again->unk_378 = 0x10;
    again->depth_dimensions = pixels;

    work->struct_6.encoder_id = Encoder;
    work->struct_6.unk_1c = 0xFFFFFFFF;
    work->struct_6.sampler_array = seen[GpuPieceSamplers];
    work->struct_6.unk_30 = work->struct_6.unk_34 = 1;
    memcpy(&work->struct_7.stamp1_addr, &renderer->pixelsStamps[0], 8);
    memcpy(&work->struct_7.stamp2_addr, &renderer->pixelsStamps[1], 8);
    work->struct_7.stamp_value = job->pixelsStamp;
    work->struct_7.ev_3d = renderer->eventPixels;
    work->struct_7.unk_24 = 1;
    work->struct_7.uuid = PixelsIdentifier;
    work->unk_buf2.unk_10 = 1;
    work->ts_pointers = (GpuTimeStampPointers){ seen[GpuPieceTimes], seen[GpuPieceTimes] + 8 };
    work->user_ts_pointers = (GpuTimeStampPointers){ seen[GpuPieceUserTimes], seen[GpuPieceUserTimes] + 8 };
    work->client_sequence = 1;

    uint8_t *steps = job->here[GpuPiecePixelsSteps], *place = steps;
    GpuStart3DCmd *start = (GpuStart3DCmd *)place;
    start->magic = StepPixels;
    start->struct1_addr = SEEN(GpuWorkCommand3D, own, struct_1);
    start->struct2_addr = SEEN(GpuWorkCommand3D, own, struct_2);
    start->buf_thing_addr = seen[GpuPieceDescription];
    start->stats_ptr = renderer->pixelsStatistics;
    start->busy_flag_ptr = SEEN(GpuWorkCommand3D, own, busy_flag);
    start->struct6_addr = SEEN(GpuWorkCommand3D, own, struct_6);
    start->struct7_addr = SEEN(GpuWorkCommand3D, own, struct_7);
    start->cmdqueue_ptr = renderer->pixelsQueue;
    start->workitem_ptr = own;
    start->context_id = renderer->context;
    start->unk_50 = 1;
    start->buffer_mgr_slot = renderer->slot;
    start->queue_cmd_count = job->pixelsStampBefore >> 8;
    start->unk_buf_ptr = SEEN(GpuWorkCommand3D, own, unk_758);
    start->unk_buf2_ptr = SEEN(GpuWorkCommand3D, own, unk_buf2);
    start->uuid = PixelsIdentifier;
    start->attachments[0] = (GpuAttachment){ .address = picture->color, .size = (uint32_t)((picture->colorBytes + 127) / 128), .unk_c = 0x17, .unk_e = 1 };
    start->num_attachments = 1;
    start->unkptr_19c = renderer->controlUnknown;
    place += sizeof *start;
    uint64_t times[] = { SEEN(GpuWorkCommand3D, own, ts1), SEEN(GpuWorkCommand3D, own, ts_pointers), SEEN(GpuWorkCommand3D, own, user_ts_pointers), SEEN(GpuWorkCommand3D, own, unk_ts) };
    place = addTime(place, 1, renderer->pixelsQueue, PixelsIdentifier, times[0], times[1], times[2], times[3]);
    place = addWait(place, 0);
    place = addTime(place, 0, renderer->pixelsQueue, PixelsIdentifier, times[0], times[1], times[2], times[3]);
    *(GpuFinalize3DCmd *)place = (GpuFinalize3DCmd){ .magic = StepPixelsEnd, .uuid = PixelsIdentifier, .stamp_addr = renderer->pixelsStamps[1], .stamp_value = job->pixelsStamp,
        .buf_thing_addr = seen[GpuPieceDescription], .buffer_mgr_addr = renderer->manager, .unk_2c = 1, .stats_ptr = renderer->pixelsStatistics,
        .struct7_addr = SEEN(GpuWorkCommand3D, own, struct_7), .busy_flag_ptr = SEEN(GpuWorkCommand3D, own, busy_flag), .cmdqueue_ptr = renderer->pixelsQueue, .workitem_ptr = own,
        .unk_5c = renderer->context, .unk_buf_ptr = SEEN(GpuWorkCommand3D, own, unk_758), .restart_branch_offset = (uint32_t)(steps - place) };
    work->microsequence_size = endSteps(steps, place + sizeof(GpuFinalize3DCmd));
}

static void makeShapes(const GpuJob *job, const GpuRenderer *renderer, const GpuPicture *picture, const Tiles *tiles) {
    const uint64_t *seen = job->seen;
    GpuWorkCommandTA *work = job->here[GpuPieceShapes];
    uint64_t own = seen[GpuPieceShapes];
    uint32_t across = tiles->largeAcross, down = tiles->largeDown;

    work->counter = 1;
    work->context_id = renderer->context;
    work->event_control_addr = renderer->control;
    work->buffer_mgr_slot = renderer->slot;
    work->buffer_mgr_addr = renderer->manager;
    work->buf_thing_addr = seen[GpuPieceDescription];
    work->unk_emptybuf_addr = renderer->nothing;

    GpuStartTACmdStruct2 *sort = &work->struct_2;
    sort->unk_0 = 0x200;
    sort->unk_8 = sort->unk_c = 0x1E3CE508;
    sort->tvb_tilemap = seen[GpuPieceTiles];
    sort->tvb_cluster_tilemaps = seen[GpuPieceTiles1];
    sort->tpc = renderer->clusters;
    sort->tvb_heapmeta_addr = FIXED(seen[GpuPieceHeap], 0x8000);
    sort->iogpu_unk_54 = 0x6B0003;
    sort->iogpu_unk_55 = 0x3A0012;
    sort->iogpu_unk_56 = 1;
    sort->tvb_cluster_meta1 = FIXED(seen[GpuPieceTiles2], 4);
    sort->unk_48 = picture->tileSettings;
    sort->unk_50 = picture->sampleSettings;
    sort->tvb_heapmeta_addr2 = seen[GpuPieceHeap];
    sort->core_mask = ~0ull;
    sort->iogpu_deflake_1 = seen[GpuPieceSettle1];
    sort->iogpu_deflake_2 = seen[GpuPieceSettle2];
    sort->unk_80 = 1;
    sort->iogpu_deflake_3 = FIXED(seen[GpuPieceSettle3], 4);
    sort->encoder_addr = picture->commands;
    sort->tvb_cluster_meta2 = seen[GpuPieceTiles3];
    sort->tvb_cluster_meta3 = seen[GpuPieceTiles4];
    sort->tiling_control = 0xA041;
    sort->pipeline_base = renderer->programs;
    sort->tvb_cluster_meta4 = FIXED(seen[GpuPieceTiles5], 0x3000);
    sort->unk_f0 = 0x20;
    sort->unk_f8 = 0x8C60;
    sort->unk_118 = 0x1C;

    work->tiling_params = (GpuTilingParameters){ .size1 = tiles->regionWords, .unk_4 = picture->sampleSettings, .unk_8 = picture->shapeSettings, .x_max = (uint16_t)(picture->width - 1), .y_max = (uint16_t)(picture->height - 1),
        .tile_count = (tiles->down - 1) << 12 | (tiles->across - 1), .x_blocks = 3 * across | 2 * across << 9 | across << 18, .y_blocks = 3 * down | 2 * down << 9 | down << 18,
        .size2 = across * down, .size3 = 2 * across * down, .unk_24 = 0x100, .unk_28 = 0x8000 };
    work->unkptr_45c = renderer->clusters;
    work->tvb_size = gpuClustersBytes(picture);
    work->microsequence_ptr = seen[GpuPieceShapesSteps];
    work->ev_3d = renderer->eventPixels;
    work->stamp_value = job->shapesStamp;

    work->struct_3.iogpu_deflake_1 = seen[GpuPieceSettle1];
    work->struct_3.encoder_id = Encoder;
    work->struct_3.unk_53c = 0xFFFFFFFF;
    work->struct_3.sampler_array = seen[GpuPieceSamplers];
    memcpy(&work->struct_3.stamp1_addr, &renderer->shapesStamps[0], 8);
    memcpy(&work->struct_3.stamp2_addr, &renderer->shapesStamps[1], 8);
    work->struct_3.stamp_value = job->shapesStamp;
    work->struct_3.ev_ta = renderer->eventShapes;
    work->struct_3.uuid2 = ShapesIdentifier;
    work->ts_pointers = (GpuTimeStampPointers){ seen[GpuPieceTimes] + 16, seen[GpuPieceTimes] + 24 };
    work->user_ts_pointers = (GpuTimeStampPointers){ seen[GpuPieceUserTimes] + 16, seen[GpuPieceUserTimes] + 24 };
    work->client_sequence = 1;

    uint8_t *steps = job->here[GpuPieceShapesSteps], *place = steps;
    GpuStartTACmd *start = (GpuStartTACmd *)place;
    start->magic = StepShapes;
    start->tiling_params_addr = SEEN(GpuWorkCommandTA, own, tiling_params);
    start->struct2_addr = SEEN(GpuWorkCommandTA, own, struct_2);
    start->buffer_mgr_addr = renderer->manager;
    start->buf_thing_addr = seen[GpuPieceDescription];
    start->stats_ptr = renderer->shapesStatistics;
    start->cmdqueue_ptr = renderer->shapesQueue;
    start->context_id = renderer->context;
    start->unk_38 = 1;
    start->buffer_mgr_slot = renderer->slot;
    start->struct3_addr = SEEN(GpuWorkCommandTA, own, struct_3);
    start->unkptr_5c = SEEN(GpuWorkCommandTA, own, unk_594);
    start->uuid = ShapesIdentifier;
    start->counter = 1;
    start->unkptr_180 = renderer->controlUnknown;
    place += sizeof *start;
    uint64_t times[] = { SEEN(GpuWorkCommandTA, own, ts1), SEEN(GpuWorkCommandTA, own, ts_pointers), SEEN(GpuWorkCommandTA, own, user_ts_pointers), SEEN(GpuWorkCommandTA, own, unk_ts) };
    place = addTime(place, 1, renderer->shapesQueue, ShapesIdentifier, times[0], times[1], times[2], times[3]);
    place = addWait(place, 1);
    place = addTime(place, 0, renderer->shapesQueue, ShapesIdentifier, times[0], times[1], times[2], times[3]);
    *(GpuFinalizeTACmd *)place = (GpuFinalizeTACmd){ .magic = StepShapesEnd, .buf_thing_addr = seen[GpuPieceDescription], .buffer_mgr_addr = renderer->manager, .stats_ptr = renderer->shapesStatistics,
        .cmdqueue_ptr = renderer->shapesQueue, .context_id = renderer->context, .struct3_addr = SEEN(GpuWorkCommandTA, own, struct_3), .uuid = ShapesIdentifier,
        .stamp_addr = renderer->shapesStamps[1], .stamp_value = job->shapesStamp, .restart_branch_offset = (uint32_t)(steps - place) };
    work->microsequence_size = endSteps(steps, place + sizeof(GpuFinalizeTACmd));
}

void makeGpuJob(const GpuJob *job, const GpuRenderer *renderer, const GpuPicture *picture) {
    Tiles tiles = tilesOf(picture);
    GpuBufferThing *description = job->here[GpuPieceDescription];
    description->unkptr_18 = job->seen[GpuPieceDescriptionMore];
    description->bm_misc_addr = renderer->managerMisc;
    uint64_t *samplers = job->here[GpuPieceSamplers];
    for (uint32_t index = 1; index < 0x400; index++) samplers[index] = index + 1;
    // Pixels wait until the shapes are sorted.
    *(GpuWorkCommandBarrier *)job->here[GpuPieceWait] = (GpuWorkCommandBarrier){ .magic = 4, .stamp_addr = renderer->shapesStamps[1], .wait_value = job->shapesStamp,
        .event = renderer->eventShapes, .stamp_self = job->pixelsStamp, .uuid = PixelsIdentifier };
    if (job->isFirst) *(GpuWorkCommandInitBM *)job->here[GpuPieceBegin] = (GpuWorkCommandInitBM){ .magic = 6, .context_id = renderer->context, .buffer_mgr_slot = renderer->slot,
        .unk_10 = renderer->blocks, .buffer_mgr_addr = renderer->manager, .stamp_value = job->shapesStamp };
    makePixels(job, renderer, picture, &tiles);
    makeShapes(job, renderer, picture, &tiles);
}

// MARK: - What stays from job to job

#define FIRMWARE_PAGE 0x8000u           // of the shapes' memory
#define NOBODY 0xFFFFFFFFu

static void makeQueue(GpuCommandQueueInfo *queue, uint64_t pointers, uint64_t ring, uint64_t jobs, uint64_t work, uint64_t context, uint32_t identifier) {
    *queue = (GpuCommandQueueInfo){ .pointers_addr = pointers, .rb_addr = ring, .job_list_addr = jobs, .gpu_buf_addr = work, .event_id = NOBODY, .unk_38 = 0xFFFFFFFFFFFF0000,
        .unk_40 = 1, .prio5 = 1, .unk_4c = NOBODY, .uuid = identifier, .unk_54 = NOBODY, .gpu_context_addr = context };
}

void makeGpuRenderer(GpuRenderer *renderer, GpuRendererMemory *here, uint64_t seen, uint32_t *pageList, uint64_t pageListSeen, uint32_t *blockList, uint64_t blockListSeen, uint64_t blocks, uint32_t blockCount) {
#define AT(field) SEEN(GpuRendererMemory, seen, field)
    renderer->blocks = blockCount;
    renderer->manager = AT(manager);
    renderer->managerMisc = AT(misc);
    renderer->nothing = AT(nothing);
    renderer->shapesQueue = AT(shapesQueue);
    renderer->pixelsQueue = AT(pixelsQueue);
    renderer->control = AT(control);
    renderer->controlUnknown = AT(control.unk_buf);
    renderer->shapesStamps[0] = AT(shapesStamp);
    renderer->shapesStamps[1] = AT(shapesStampToo);
    renderer->pixelsStamps[0] = AT(pixelsStamp);
    renderer->pixelsStamps[1] = AT(pixelsStampToo);

    here->context = (GpuGPUContextData){ .queue_table_index = 0xFF, .pid_table_index = 0xFF, .unk_5 = 1, .unk_1e = 0xFF, .unk_23 = 2 };
    here->jobs.last_head = AT(jobs);
    here->shapesPointers.rb_size = here->pixelsPointers.rb_size = GPU_QUEUE_LENGTH;
    makeQueue(&here->shapesQueue, AT(shapesPointers), AT(rings[GpuShapes]), AT(jobs), AT(work[GpuShapes]), AT(context), 0x7A0000 | renderer->slot);
    makeQueue(&here->pixelsQueue, AT(pixelsPointers), AT(rings[GpuPixels]), AT(jobs), AT(work[GpuPixels]), AT(context), 0x3D0000 | renderer->slot);
    here->shapesStamp = here->shapesStampToo = GPU_SHAPES_STAMP | renderer->slot << 16;
    here->pixelsStamp = here->pixelsStampToo = GPU_PIXELS_STAMP | renderer->slot << 16;
    here->control = (GpuEventControl){ .event_count_addr = AT(eventCount), .unk_10 = 0x50 };
    for (uint32_t index = 0; index < sizeof here->control.unk_buf; index++) here->control.unk_buf[index] = 0xFF;

    uint32_t pagesPerBlock = GPU_BLOCK_BYTES / FIRMWARE_PAGE, firstPage = (uint32_t)(blocks / FIRMWARE_PAGE);
    for (uint32_t block = 0; block < blockCount; block++) blockList[block * 2] = firstPage + block * pagesPerBlock;
    for (uint32_t page = 0; page < blockCount * pagesPerBlock; page++) pageList[page] = firstPage + page;
    here->blockControl.total = here->blockControl.wptr = blockCount;
    here->misc.cpu_flag = 1;
    here->manager = (GpuBufferManagerInfo){ .cur_id = NOBODY, .page_list_addr = pageListSeen, .page_list_size = GPU_PAGE_LIST_BYTES, .page_count = blockCount * pagesPerBlock, .unk_30 = 0xD1A,
        .block_count = blockCount, .block_list_addr = blockListSeen, .block_ctl_addr = AT(blockControl), .last_page = blockCount * pagesPerBlock - 1, .block_size = GPU_BLOCK_BYTES,
        .counter_addr = AT(counter), .unk_80 = 1, .unk_84 = 0x66CC, .unk_88 = 0x2244 };
#undef AT
}
