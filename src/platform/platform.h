#ifndef OPEN_WEB_PLATFORM_H
#define OPEN_WEB_PLATFORM_H

/* Platform.h consolidates different ways of achieving the same thing between different platforms portable functions
 * If you want to see how a platform implements something look at the applicable function in one of these files:
 * doswatb.c - Dos16/32 (DJGPP/OWatcom, DOS on IBM compatibles using WATT32 as the TCP stack on a packet driver)
 * mscrtdl.c - Win32/NT (MingW & MSVC6, 80386 compatible on Windows 95A or later)
 * posix01.c - nix-like (Clang and GCC, should work well with C89/POSIX.1-2001 compliant systems like *BSD, Haiku, OSX)
 */

#ifdef NDEBUG
#define LINEDBG
#elif DBGHALT
#define LINEDBG printf("%s:%d\n", __FILE__, __LINE__); do {} while(getchar() != '\n')
#else
#define LINEDBG printf("%s:%d\n", __FILE__, __LINE__)
#endif

#ifndef __STDC_VERSION__
#define inline
#endif

#ifdef MOCK

#include "mockput.h"

#endif

#ifdef _WIN32

/* Disable unknown pragma warning */
#pragma warning(disable:4068)

#include "mscrtdl.h"

#elif WATT32

#include "doswatb.h"

#else

#include "posix01.h"

#endif

#pragma region Network Adapter Discovery

#ifdef PLATFORM_NET_ADAPTER

#define ADAPTER_NAME_LENGTH 512

typedef struct Address {
	sa_family_t type;
	char address[INET6_ADDRSTRLEN];
} Address;

typedef struct AddressArray {
	size_t size;
	Address *array;
} AddressArray;

typedef struct Adapter {
	char name[ADAPTER_NAME_LENGTH];
	AddressArray addresses;
} NetworkAdapter;

typedef struct AdapterAddressArray {
	size_t size;
	NetworkAdapter *adapter;
} AdapterAddressArray;

/**
 * Build an adapter address array structure containing all the network adapters and addresses of the system
 * @param family In: IP address versions to include choose between AF_INET, AF_INET6 or AF_UNSPEC for both
 * @return The adapter address array for your application to parse through
 * @remark Return result must be freed with platformFreeAdapterInformation()
 */
AdapterAddressArray *platformGetAdapterInformation(sa_family_t family);

/**
 * Free an adapter address array created with platformGetAdapterInformation()
 * @param array In: The adapter address array to be freed
 */
void platformFreeAdapterInformation(AdapterAddressArray *array);

/**
 * Add an entry to the adapter address array
 * @param array In: The array to add the new entry to
 * @param adapter In: The string name that represents this adapter (differs depending on underlying system)
 * @param type In: Family type of the ip string, choose between AF_INET or AF_INET6
 * @param ip In: A human-readable representation of the ip address (and only the ip address)
 */
void platformFindOrCreateAdapterIp(AdapterAddressArray *array, const char *adapter, sa_family_t type,
                                   char ip[INET6_ADDRSTRLEN]);

#endif

#pragma endregion

#pragma region Network Bind & Listen

#ifdef PLATFORM_NET_LISTEN

/**
 * Accept a connection from a listen socket
 * @param fromSocket In: the listen socket to accept the new socket from
 * @return A new established socket from the client
 */
SOCKET platformAcceptConnection(SOCKET fromSocket);

/**
 * Bind one of any ports mentioned in a string
 * @param listenSocket In: The socket to attempt to bind a listen port to
 * @param socketAddress In: The socket address structure get use as binding information
 * @param port In: A string with all the potential ports in it
 * @return 0 on successful bind, otherwise error
 */
char platformBindPort(const SOCKET *listenSocket, struct sockaddr *socketAddress, const char *port);

/**
 * Close any open sockets in the file descriptor
 * @param sockets In: the array of sockets to close all open sockets on, the first entry should be the number of sockets
 */
void platformCloseBindSockets(const SOCKET *sockets);

/**
 * Start up the server
 * @param family In: protocol to start the server under
 * @param ports In: A port of comma separated ports to try to bind to from left to right
 * @param err Out: The const string to describe an error
 * @return heap allocation of an array of sockets on success, NULL on error
 * @remark value must be freed when server is stopped
 */
SOCKET *platformServerStartup(sa_family_t family, char *ports, char **err);

#endif

#pragma endregion

#pragma region Argv & System Execution Call

#ifdef PLATFORM_SYS_ARGV

/**
 * Interpret a string as a command prompt and convert it into an argv array
 * @param str The string to be converted
 * @return NULL on error, otherwise a NULL terminated argv array
 * @remark The use of quotation marks will be interpreted as a string escape
 */
char **platformArgvConvertString(const char *str);

/**
 * Get the argv position of the flag parameter (and optionally the argument)
 * @param argc In: argc from main()
 * @param argv In: argv from main()
 * @param shortFlag Optional In: The short flag to look for, pass '\0' to omit
 * @param longFlag Optional In: The long flag to look for, pass NULL to omit
 * @param optArg Optional Out: The argument of the flag or NULL if there wasn't one, pass NULL to omit
 * @return The position of the flag in argv or 0 if the flag couldn't be found
 */
int platformArgvGetFlag(int argc, char **argv, char shortFlag, const char *longFlag, char **optArg);

/**
 * Free an argv array made by platformArgvConvertString
 * @param argv The string to free
 */
void platformArgvFree(char **argv);

#endif

#ifdef PLATFORM_SYS_EXEC

/**
 * Run a program and suspend until it has finished
 * @param args The arguments to run, use 'platformArgvConvertString' to convert from string if required
 * @return NULL on success, user-friendly error message otherwise
 */
char *platformExecRunWait(const char** args);

#endif

#pragma endregion

/**
 * Determine whether standard output is connected to a terminal
 * @return 1 when standard output is a terminal, 0 when it is not, or -1 when detection is unavailable
 */
int platformTerminalIsSmart(void);

/**
 * Determine whether standard input and output are connected to terminals
 * @return 1 when both standard streams are terminals, 0 otherwise
 */
int platformTerminalIsInteractive(void);

/**
 * Wrapper around reallocation that gracefully hands control back to the caller in the event of a failure
 * @param heap In-out: pointer to the allocation pointer
 * @param elementSize In: size of the elements being allocated
 * @param elementNumber In: number of elements to allocate
 * @return 0 on success other on allocation error
 * @note in the event of an allocation error the existing allocation will remain unchanged
 */
char platformHeapResize(void **heap, size_t elementSize, size_t elementNumber);

/**
 * Concatenate one string to another and start a new heap allocation if required
 * @param alloc The variable to append a string to
 * @param append The data to append to 'alloc'
 * @return NULL on success, user-friendly error message otherwise
 */
const char *platformHeapStringAppend(char **alloc, const char *append);

/**
 * Like platformHeapStringAppend() except the appended string will be freed from the heap
 * @param alloc The variable to append a string to
 * @param append The data to append to 'alloc' which will be freed
 * @return NULL on success, user-friendly error message otherwise
 * @remark 'append' will be freed from the heap regardless of success or failure.
 * If this isn't what you want use 'platformHeapStringAppend()' instead.
 */
const char *platformHeapStringAppendAndFree(char **alloc, char *append);

/**
 * Combine two path strings together
 * @param output Out: A string buffer with at least the combine amount of space for path1 and path 2
 * @param path1 In: The string to combine on the left
 * @param path2 In: The string to combine on the right
 * @remark It is the callers responsibility to make sure that output is equal or larger
 * than strlen(path1) + strlen(path2) + 2
 */
void platformPathCombine(char *output, const char *path1, const char *path2);

/**
 * Get the name on the end of the path
 * @param path The path to get the end of
 * @return The end of the path on success or NULL on error
 * @remark Depending on circumstances returned pointer could be either be a sub-string or its own heap allocation.
 * In case of the latter the caller must free the allocation itself. Check for and handle this condition like so:
 * @code
 * char *l = uriPathLast(p);
 * if (l && (l &lt p || l &gt &p[strlen(p) + 1]))
 *     free(l);
 * @endcode
 * @note If the last node in the path has a trailing '/' it will be removed from the returned value
 */
char *platformPathLast(const char *path);

/**
 * Get the absolute path from a relative path
 * @param path In: the relative path to convert
 * @return The absolute path
 */
char *platformRealPath(const char *path);

/**
 * Free any memory resources that platformServerProgramInit() allocated
 */
void platformIpStackExit(void);

/**
 * Allocate any memory resources that this platform may need to run network services
 * @return NULL on success, user-friendly error message otherwise
 */
char *platformIpStackInit(void);

/**
 * Attach signals to comment interrupts
 * @param noAction In: The function to callback on pipe errors
 * @param shutdownCrash In: The function to callback on crashes
 * @param shutdownProgram In: The function to callback on graceful exiting signals
 */
void platformConnectSignals(void(*noAction)(int), void(*shutdownCrash)(int), void(*shutdownProgram)(int));

/**
 * Get the ipv4 or ipv6 address of a TCP socket as a human-readable string
 * without having to worry about the systems underlying capabilities
 * @param addr In: the socket to get the address of
 * @param ipStr Out: the char array to use
 * @param family Out: Family type of returned string (ipv4 or ipv6)
 */
void platformGetIpString(struct sockaddr *addr, char ipStr[INET6_ADDRSTRLEN], sa_family_t *family);

/**
 * Get the port number of a TCP socket as an unsigned 16-bit integer
 * without having to worry about the systems underlying capabilities
 * @param addr In: the socket to get the port of
 * @return The port number of this socket
 */
unsigned short platformGetPort(struct sockaddr *addr);

/**
 * Check if the platform is know to have a stable IPv6 stack
 * @return return non-zero if IPv6 is supported or zero if you should only run IPv4 era functions in your application
 */
int platformOfficiallySupportsIpv6(void);

/**
 * Get an HTTP formatted string of the time
 * @param clock In: The time to be converted into a string
 * @param timeStr Out: The HTTP formatted representation of the time
 */
void platformGetTime(const void *clock, char *timeStr);

/**
 * Get the HTTP formatted string of the current system time
 * @param timeStr Out: The HTTP formatted representation of the time
 */
void platformGetCurrentTime(char *timeStr);

/**
 * Get a platform neutral implementation of time
 * @param clock In: The time to be converted
 * @param timeStructure Out: The time structure
 * @return zero on success, other on error
 */
char platformGetTimeStruct(const void *clock, PlatformTimeStruct *timeStructure);

/**
 * Convert a PlatformTimeStruct into the RFC 1123 formatted string
 * @param time In: The time to reference
 * @param str Out: A string of at least 30 characters to put the RFC 1123 date into
 */
void platformTimeStructToStr(const PlatformTimeStruct *time, char *str);

/**
 * Convert HTTP date-time string to a platform neutral implementation time
 * @param str In: The HTTP date-time string to be converted
 * @param time Out: The time structure
 * @return zero on success, other on error
 */
char platformTimeGetFromHttpStr(const char *str, PlatformTimeStruct *time);

/**
 * Compare two time structures to see which one has the later date
 * @param t1 In: The first time structure to compare
 * @param t2 In: The second time structure
 * @return 0 when there is no time difference, 1 if t2 is newer than t1, -1 if t2 is older than t1
 */
int platformTimeStructCompare(const PlatformTimeStruct *t1, const PlatformTimeStruct *t2);

/**
 * Open a directory path in a platform portable way
 * @param path In: The directory to be opened
 * @return NULL on error, else a directory struct pointer that can be used on other platformDir functions
 * @remark Returned result must be freed with platformDirClose()
 */
PlatformDir *platformDirOpen(const char *path);

/**
 * Free the pointer created by platformDirOpen()
 * @param self In: A pointer created from platformDirOpen() to free
 */
void platformDirClose(PlatformDir *self);

/**
 * Get the path this PlatformDir is pointing to
 * @param self In: A pointer created from platformDirOpen()
 * @return The path this PlatformDir is referencing its entries from
 * @remark Do not free or write to the returning string
 */
const char *platformDirPath(const PlatformDir *self);

/**
 * Get the First/Next entry
 * @param self In: A pointer created from platformDirOpen()
 * @return A PlatformDirEntry pointer that can be used with platformDirEntry functions
 * @remark Do not free or write to the returning pointer struct
 */
PlatformDirEntry *platformDirRead(const PlatformDir *self);

/**
 * Get the name of the file/folder in the entry
 * @param entry In: The entry to get the filename from
 * @param length Out: The length of the string being returned
 * @return A string containing the name of the file or folder
 * @remark Do not free returned value, copy value if required beyond entry scope
 */
const char *platformDirEntryGetName(const PlatformDirEntry *entry, size_t *length);

/**
 * Get the file status of the file/folder in the entry
 * @param entry In: The entry to get the filename from
 * @param self In: A pointer created from platformDirOpen() and used by platformDirRead() to get the entry variable
 * @param st Out: A pointer to a struct to populate with the entries meta information
 * @return zero on failure, other when successful
 */
char platformDirEntryGetStats(const PlatformDirEntry *entry, PlatformDir *self, PlatformFileStat *st);

/**
 * Check if entry is hidden file/folder from the platforms point of view
 * @param entry In: The entry to check if the file/folder is hidden from
 * @return zero if visible, other on hidden
 */
char platformDirEntryIsHidden(const PlatformDirEntry *entry);

/**
 * Check if entry is a Directory (aka Folder)
 * @param entry In: The entry to check if the file/folder is a folder
 * @param self In: A pointer created from platformDirOpen() and used by platformDirRead() to get the entry variable
 * @param st In-Out-Optional: A pointer to a struct that may already contain entry stats (to prevent unnecessary lookup)
 * @return Zero if not a directory/folder, other if it is a directory/folder
 */
char platformDirEntryIsDirectory(const PlatformDirEntry *entry, PlatformDir *self, PlatformFileStat **st);

/**
 * Get the status structure of a file
 * @param path In: string with the path to the file
 * @param fileStat Out: the stat file structure to populate
 * @return zero on success, other on error
 */
int platformFileStat(const char *path, PlatformFileStat *fileStat);

/**
 * Get if the file/folder in this stat structure is a directory
 * @param stat In: the stat file structure
 * @return zero if not a directory, other if it is a directory
 */
char platformFileStatIsDirectory(const PlatformFileStat *stat);

/**
 * Get if the file/folder in this stat structure is a regular file
 * @param stat In: the stat file structure
 * @return zero if not a regular file, other if it is a regular file
 */
char platformFileStatIsFile(const PlatformFileStat *stat);

/**
 * Same as platformGetRealPath except Get the absolute path of a directory including drive letters on DOS-like
 * @param path In: The path to expand into a full path
 * @return The full path or NULL or error
 */
char *platformGetDiskPath(char *path);

/**
 * Get the working directory of the process
 * @param buffer In-out: The buffer to store the working directory into
 * @param length In: The maximum length of buffer
 * @return a pointer to buffer on success, NULL on failure
 */
char *platformGetWorkingDirectory(char *buffer, size_t length);

/**
 * Convert a path from the HTTP request into a system path for opening the file.
 * @param rootPath In: The root path of the server
 * @param webPath In: The HTTP request path
 * @param absolutePath Out: The absolute system file path representation
 * @return 0 on success, appropriate HTTP response code on failure
 * @remark If the path was longer then FILENAME_MAX this function will return response code 500
 */
short platformPathWebToSystem(const char *rootPath, const char *webPath, char *absolutePath);

/**
 * Convert a path from a file scheme path to a native system path.
 * @param path In: The file scheme path to convert to a native system path
 * @return NULL on failure, allocated memory containing the native system path on success
 */
char *platformPathFileSchemePathToSystem(const char *path);

/**
 * Convert a file scheme uri to a native system path.
 * @param path In: The file scheme uri to convert to a native system path
 * @return NULL on failure, allocated memory containing the native system path on success
 */
char *platformPathFileSchemeToSystem(char *path);

/**
 * Convert a path from a native system path to a file scheme path.
 * @param path In: The native system path to convert to a file scheme path
 * @return NULL on failure, allocated memory containing the file scheme on success
 */
char *platformPathSystemToFileScheme(const char *path);

/**
 * Change the working directory
 * @param path The directory to set as the new working directory
 * @returns 0 on success, other on failure
 */
int platformPathSystemChangeWorkingDirectory(const char *path);

/**
 * Open a file with the largest bit offset the platform supports
 * @param fileName In: Path to file
 * @param fileMode In: Modes to use on the file
 * @return The platforms native open file type
 * @remark Return value must be run through platformFileClose() before freeing memory or leaving scope
 */
PlatformFile platformFileOpen(const char *fileName, const char *fileMode);

/**
 * Close a file opened with platformFileOpen
 * @param stream In: The file stream to be closed
 * @return 0 on success, other on error
 */
int platformFileClose(PlatformFile stream);

/**
 * Check if the stream is at the end of the file or not
 * @param stream In: The file stream to check if at the end of the file of
 * @return 0 when stream is at the end, positive number when stream is not at the end, negative number on error
 */
int platformFileAtEnd(PlatformFile stream);

/**
 * Seek through a file stream created with platformFileOpen to a certain position
 * @param stream In: The file stream to seek on
 * @param offset In: The amount of bytes to seek, use a negative number to rewind
 * @param whence In: Where to seek from, start, end or current position
 * @return 0 on success, other on error
 */
int platformFileSeek(PlatformFile stream, PlatformFileOffset offset, int whence);

/**
 * Get the current seek position of a stream created with platformFileOpen
 * @param stream In: The stream to get the position of
 * @return The position of the stream on success, -1 on error
 */
PlatformFileOffset platformFileTell(PlatformFile stream);

/**
 * Read the stream created with platformFileOpen into a memory buffer
 * @param buffer Out: The memory buffer to write to
 * @param size In: the number of elements to read
 * @param n In: the size of each element to be read
 * @param stream In: the stream to read from
 * @return The number of elements read or 0 when no elements have been read
 */
size_t platformFileRead(void *buffer, size_t size, size_t n, PlatformFile stream);

#ifdef PLATFORM_SYS_WRITE

/**
 * Write to a stream created with platformFileOpen from a memory buffer
 * @param buffer In: The memory buffer to read from
 * @param size In: the number of elements to read
 * @param n In: the size of each element to be read
 * @param stream In: the stream to write to
 * @return The number of bytes written read or 0 when no elements have been written
 */
size_t platformFileWrite(const void *buffer, size_t size, size_t n, PlatformFile stream);

#endif

/**
 * Open a temporary file stream
 * @return The platforms native memory stream
 * @remark Return value must be run through platformMemoryStreamFree() before freeing memory or leaving scope
 */
FILE *platformMemoryStreamNew(void);

/**
 * Free a memory stream
 * @param stream The memory stream to free
 */
void platformMemoryStreamFree(FILE *stream);

/**
 * Seek through a memory stream created with platformMemoryStreamNew to a certain position
 * @param stream In: The memory stream to seek on
 * @param offset In: The amount of bytes to seek, use a negative number to rewind
 * @param origin In: Where to seek from, start, end or current position
 * @return
 */
int platformMemoryStreamSeek(FILE *stream, long offset, int origin);

/**
 * Get the current seek position of a stream created with platformMemoryStreamNew
 * @param stream In: The stream to get the position of
 * @return The position of the stream on success, -1 on error
 */
long platformMemoryStreamTell(FILE *stream);

/**
 * Wait for a some time
 * @param ms The time to wait in milliseconds (1000 milliseconds = 1 second)
 */
void platformSleep(unsigned int ms);

/**
 * Set the socket to be blocking or non-blocking in a platform-agnostic way
 * @param socket In: The socket to set blocking to
 * @param blocking In: Should the socket block? 0 for non-blocking other for blocking
 * @return -1 on error, other on success. Call platformSocketGetLastError for more information
 */
int platformSocketSetBlock(SOCKET socket, char blocking);

/**
 * Get the last socket error in a platform-agnostic way
 * @return The error the socket returned
 */
int platformSocketGetLastError(void);

/**
 * Like strstr() but case-insensitive
 * @param haystack The string to look in
 * @param needle The search term to look for
 * @return Pointer within haystack to the first instance of needle found, otherwise NULL
 */
char *platformStringFindNeedle(const char *haystack, const char *needle);

/**
 * Like strstr() but case-insensitive and with length specified
 * @param haystack The string to look in
 * @param needle The search term to look for
 * @param haystackLen The length of the haystack
 * @param needleLen The length of the needle
 * @return Pointer within haystack to the first instance of needle found, otherwise NULL
 */
char *platformStringFindNeedleRaw(const char *haystack, const char *needle, size_t haystackLen, size_t needleLen);

/**
 * Like strstr() but case-insensitive and checks that the needle is a word
 * @param haystack The string to look in
 * @param needle The word to look for
 * @return Pointer within haystack to the first instance found, otherwise NULL
 */
char *platformStringFindWord(const char *haystack, const char *needle);

/**
 * Get a folder path suitable for writing a temporary file
 * @return Path to a temporary folder or NULL on error
 * @remark Do not free returning string
 */
const char *platformTempDirectoryGet(void);

/**
 * Get a file path in a temporary directory
 * @param fileName The filename to acquire
 * @return Path to a temporary folder with the filename appended or NULL on error
 * @remark Free returning string when before leaving scope
 */
char *platformTempFilePath(const char *fileName);

#endif /* OPEN_WEB_PLATFORM_H */
