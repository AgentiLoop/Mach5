#ifndef X51_ERRNO_H
#define X51_ERRNO_H
#include "X51Errors.h"
int *x51ErrorPlace(void);
#define errno (*x51ErrorPlace())      // each thread has its own
#define EPERM X51ErrorNotPermitted
#define ENOENT X51ErrorNotFound
#define ESRCH X51ErrorNoSuchProcess
#define EINTR X51ErrorInterrupted
#define EIO X51ErrorDevice
#define ENOEXEC X51ErrorNotExecutable
#define EBADF X51ErrorBadDescriptor
#define ECHILD X51ErrorNoChildren
#define EAGAIN X51ErrorWouldBlock
#define ENOMEM X51ErrorOutOfMemory
#define EACCES X51ErrorAccessDenied
#define EFAULT X51ErrorBadAddress
#define EBUSY X51ErrorBusy
#define EEXIST X51ErrorExists
#define ENOTDIR X51ErrorNotDirectory
#define EISDIR X51ErrorIsDirectory
#define EINVAL X51ErrorInvalid
#define ENOTTY X51ErrorNotTerminal
#define ENOSPC X51ErrorNoSpace
#define EROFS X51ErrorReadOnly
#define EPIPE X51ErrorBrokenPipe
#define ENAMETOOLONG X51ErrorNameTooLong
#define ENOSYS X51ErrorNotSupported
#define ENOTEMPTY X51ErrorNotEmpty
#define ELOOP X51ErrorTooManySymbolicLinks
#define EMSGSIZE X51ErrorMessageTooLong
#define ENETDOWN X51ErrorNoNetwork
#define ECONNRESET X51ErrorConnectionLost
#define ENOTCONN X51ErrorNotConnected
#define ETIMEDOUT X51ErrorTimedOut
#define ECONNREFUSED X51ErrorRefused
#define EHOSTUNREACH X51ErrorUnreachable
#endif
