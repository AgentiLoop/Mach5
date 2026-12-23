// Bytes going from one program to another, and waiting for any of several things.
#include "Kernel.h"

int initializeQueue(ByteQueue *queue) {
    queue->bytes = kernelAllocate(BYTE_QUEUE_CAPACITY);
    queue->start = queue->count = 0;
    return queue->bytes ? 0 : -X51ErrorOutOfMemory;
}

void destroyQueue(ByteQueue *queue) {
    if (queue->bytes) kernelRelease(queue->bytes, BYTE_QUEUE_CAPACITY);
    queue->bytes = NULL;
}

uint32_t queueSpace(const ByteQueue *queue) { return BYTE_QUEUE_CAPACITY - queue->count; }

uint32_t putInQueue(ByteQueue *queue, const uint8_t *bytes, uint32_t count) {
    uint32_t copied = 0;
    if (count > queueSpace(queue)) count = queueSpace(queue);
    while (copied < count) {
        uint32_t end = (queue->start + queue->count) % BYTE_QUEUE_CAPACITY, portion = BYTE_QUEUE_CAPACITY - end;
        if (portion > count - copied) portion = count - copied;
        memcpy(queue->bytes + end, bytes + copied, portion);
        queue->count += portion;
        copied += portion;
    }
    return copied;
}

uint32_t takeFromQueue(ByteQueue *queue, uint8_t *bytes, uint32_t capacity) {
    uint32_t copied = 0;
    if (capacity > queue->count) capacity = queue->count;
    while (copied < capacity) {
        uint32_t portion = BYTE_QUEUE_CAPACITY - queue->start;
        if (portion > capacity - copied) portion = capacity - copied;
        memcpy(bytes + copied, queue->bytes + queue->start, portion);
        queue->start = (queue->start + portion) % BYTE_QUEUE_CAPACITY;
        queue->count -= portion;
        copied += portion;
    }
    return copied;
}

// MARK: - Pipes

int createPipe(Pipe **result) {
    Pipe *pipe = kernelAllocate(sizeof *pipe);
    if (!pipe) return -X51ErrorOutOfMemory;
    if (initializeQueue(&pipe->queue) < 0) { kernelRelease(pipe, sizeof *pipe); return -X51ErrorOutOfMemory; }
    pipe->readerCount = pipe->writerCount = 1;
    *result = pipe;
    return 0;
}

int readPipe(Pipe *pipe, uint8_t *bytes, uint32_t capacity, int isNonblocking) {
    while (pipe->queue.count == 0) {
        if (pipe->writerCount == 0) return 0;
        if (isNonblocking) return -X51ErrorWouldBlock;
        int status = sleepOn(pipe, 1, 0);
        if (status < 0) return status;
    }
    uint32_t count = takeFromQueue(&pipe->queue, bytes, capacity);
    notifyStream(pipe);
    return (int)count;
}

int writePipe(Pipe *pipe, const uint8_t *bytes, uint32_t count, int isNonblocking) {
    uint32_t written = 0;
    while (written < count) {
        if (pipe->readerCount == 0) {
            if (written) return (int)written;
            signalProcess(currentProcess, X51SignalBrokenPipe);
            return -X51ErrorBrokenPipe;
        }
        uint32_t portion = putInQueue(&pipe->queue, bytes + written, count - written);
        written += portion;
        if (portion) { notifyStream(pipe); continue; }
        if (isNonblocking) return written ? (int)written : -X51ErrorWouldBlock;
        int status = sleepOn(pipe, 1, 0);
        if (status < 0) return written ? (int)written : status;
    }
    return (int)written;
}

void closePipeEnd(Pipe *pipe, int isWriter) {
    if (isWriter) pipe->writerCount--; else pipe->readerCount--;
    notifyStream(pipe);
    if (pipe->readerCount || pipe->writerCount) return;
    destroyQueue(&pipe->queue);
    kernelRelease(pipe, sizeof *pipe);
}

// MARK: - Waiting for one of several

static const char pollers;

void notifyStream(const void *channel) {
    wakeSleepers(channel);
    wakeSleepers(&pollers);
}

#define LONGEST_POLL 64u

int pollDescriptors(UserAddress address, uint32_t entryCount, int32_t timeoutMilliseconds) {
    struct X51PollEntry entries[LONGEST_POLL];
    if (entryCount > LONGEST_POLL) return -X51ErrorInvalid;
    int status = copyFromUser(entries, address, entryCount * sizeof entries[0]);
    if (status < 0) return status;
    uint64_t wakeTime = timeoutMilliseconds > 0 ? readTimeBase() + ticksFromMilliseconds((uint32_t)timeoutMilliseconds) : 0;
    for (int timedOut = 0;;) {
        int readyCount = 0;
        for (uint32_t index = 0; index < entryCount; index++) {
            OpenFile *file;
            entries[index].ready = 0;
            if (entries[index].descriptor < 0) continue;
            status = fileFromDescriptor(entries[index].descriptor, &file);
            if (status < 0) return status;
            entries[index].ready = (uint32_t)fileReadiness(file) & (entries[index].wanted | X51_POLL_HANGUP);
            if (entries[index].ready) readyCount++;
        }
        if (readyCount || timeoutMilliseconds == 0 || timedOut) {
            status = copyToUser(address, entries, entryCount * sizeof entries[0]);
            return status < 0 ? status : readyCount;
        }
        status = sleepOn(&pollers, 1, wakeTime);
        if (status < 0) return status;
        timedOut = status == 1;
    }
}
