// Every X51 error, as the kernel and the Strata volume code return it (negated).
#ifndef X51_ERRORS_H
#define X51_ERRORS_H

enum X51Error {
    X51ErrorNotPermitted = 1,
    X51ErrorNotFound = 2,
    X51ErrorNoSuchProcess = 3,
    X51ErrorInterrupted = 4,
    X51ErrorDevice = 5,
    X51ErrorArgumentsTooLong = 7,
    X51ErrorNotExecutable = 8,
    X51ErrorBadDescriptor = 9,
    X51ErrorNoChildren = 10,
    X51ErrorWouldBlock = 11,
    X51ErrorOutOfMemory = 12,
    X51ErrorAccessDenied = 13,
    X51ErrorBadAddress = 14,
    X51ErrorBusy = 16,
    X51ErrorExists = 17,
    X51ErrorNotDirectory = 20,
    X51ErrorIsDirectory = 21,
    X51ErrorInvalid = 22,
    X51ErrorTooManyFiles = 24,
    X51ErrorNotTerminal = 25,
    X51ErrorFileTooLarge = 27,
    X51ErrorNoSpace = 28,
    X51ErrorCannotSeek = 29,
    X51ErrorReadOnly = 30,
    X51ErrorTooManyLinks = 31,
    X51ErrorBrokenPipe = 32,
    X51ErrorNameTooLong = 36,
    X51ErrorNotSupported = 38,
    X51ErrorNotEmpty = 39,
    X51ErrorTooManySymbolicLinks = 40,
    X51ErrorNoAttribute = 61,
    X51ErrorDamaged = 74,        // a block does not match its checksum
    X51ErrorMessageTooLong = 90,
    X51ErrorNoNetwork = 100,
    X51ErrorConnectionLost = 104,
    X51ErrorNotConnected = 107,
    X51ErrorTimedOut = 110,
    X51ErrorRefused = 111,
    X51ErrorUnreachable = 113,
    X51ErrorNotSecure = 120,        // no keys could be agreed on
    X51ErrorNotTrusted = 121,       // nobody known vouches for the server
    X51ErrorOtherServer = 122,      // its certificate is for another name
    X51ErrorNotValidNow = 123       // or for another time
};

#endif
