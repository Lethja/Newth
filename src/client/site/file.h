#ifndef NEW_DL_FILE_H
#define NEW_DL_FILE_H

typedef struct FileSite {
	char *fullUri;
	PlatformFile file;
	SiteFileMeta meta;
} FileSite;

void fileSiteSchemeFree(FileSite *self);

char *fileSiteSchemeNew(FileSite *self, const char *path);

void fileSiteSchemeDirectoryListingClose(void *listing);

char *fileSiteSchemeDirectoryListingEntryStat(void *listing, const void *entry, SiteFileMeta *meta);

void *fileSiteSchemeDirectoryListingOpen(const FileSite *self, const char *path);

void *fileSiteSchemeDirectoryListingRead(void *listing);

char *fileSiteSchemeWorkingDirectoryGet(const FileSite *self);

int fileSiteSchemeWorkingDirectorySet(FileSite *self, const char *path);

void fileSiteSchemeFileClose(FileSite *self);

int fileSiteSchemeFileAtEnd(const FileSite *self);

SOCK_BUF_TYPE fileSiteSchemeFileRead(const FileSite *self, char *buffer, SOCK_BUF_TYPE size);

SiteFileMeta *fileSiteSchemeStatOpenMeta(const FileSite *self, const char *path);

const char *fileSiteSchemeFileOpenRead(FileSite *self, const char *path, PlatformFileOffset start, PlatformFileOffset end);

const char *fileSiteSchemeFileOpenAppend(FileSite *self, const char *path, PlatformFileOffset start, PlatformFileOffset end);

const char *fileSiteSchemeFileOpenWrite(FileSite *self, const char *path);

SOCK_BUF_TYPE fileSiteSchemeFileWrite(const FileSite *self, char *buffer, SOCK_BUF_TYPE size);

#endif /* NEW_DL_FILE_H */
