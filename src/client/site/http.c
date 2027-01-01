#include "../site.h"
#include "http.h"
#include "../../client/err.h"
#include "../../common/hex.h"
#include "../uri.h"
#include "../xml.h"

#include <stddef.h>
#include <stdlib.h>
#include <time.h>
#include <limits.h>

#pragma region Static Helper Functions

/**
 * Check if the HTTP response is generally considered a good one that can proceed
 * @param response The response string created by ioHttpResponseHeaderEssential()
 * @return Non-zero on good responses (200 OK), zero on bad responses (404 NOT FOUND or 500 INTERNAL SERVER ERROR)
 */
static inline char HttpResponseOk(const char *response) {
	switch (response[0]) {
		case '2':
			return 1;
		default:
			return 0;
	}
}

/**
 * Give the closest system error message to the HTTP response
 * @param response The HTTP response to convert to a system error
 * @return A system error or -1 if there isn't a good match
 */
static inline int HttpResponseToSystemError(const char *response) {
	switch (response[0]) {
		case '1':
		case '2':
			return 0;
		case '4':
			switch (response[1]) {
				case '0':
					switch (response[2]) {
						case '0':
							return EFAULT;
						case '1':
						case '2':
						case '3':
							return EPERM;
						case '4':
							return ENOENT;
						default:
							return EINVAL;
					}
				default:
					return EINVAL;
			}
		default:
			return EINVAL;
	}
}

/**
 * Attempt to detect if this page can be considered a file directory page from information in the header
 * @param header The header to use to determine if this page is a directory listing
 * @return Zero if not a directory listing, positive number for a directory listing, negative number if unsure
 */
static inline char HttpResponseIsDir(const char *header) {
	char *ptr;
	ioHttpResponseHeaderFind(header, "Content-Disposition", &ptr);
	if (ptr) {
		const char *p = platformStringFindNeedle(ptr, "attachment");
		free(ptr);
		if (p)
			return 0;
	}

	ioHttpResponseHeaderFind(header, "Content-Type", &ptr);

	if (ptr) {
		const char *p = platformStringFindNeedle(ptr, "text/html");
		free(ptr);
		if (p)
			return 1;
	}

	return -1;
}

/**
 * Verify that a link is a direct subdirectory of a particular site path
 * @param path The site path details to check again
 * @param link The link to verify
 * @return Non-zero if link is a direct subdirectory of path, otherwise zero
 */
static inline char LinkPathIsDirectSub(const UriDetails *path, const char *link) {
	const char *p = strstr(link, "://");

	if (p) {
		UriDetails linkUri = uriDetailsNewFrom(link);
		if (linkUri.scheme && path->scheme && !strcmp(linkUri.scheme, path->scheme) &&
		    linkUri.host && path->host && !strcmp(linkUri.host, path->host) &&
		    uriDetailsGetPort(&linkUri) == uriDetailsGetPort(path)) { /* Is the same site */
			if (strstr(linkUri.path, path->path) == linkUri.path) {
				const char c = strchr(&linkUri.path[strlen(path->path) + 1], '/') ? 0 : 1; /* 0 if multiple levels down */
				uriDetailsFree(&linkUri);
				return c;
			}
		}

		uriDetailsFree(&linkUri);
		return 0;
	}
	if (link[0] == '.') /* No hidden or parent directories allowed */
		return 0;
	if (link[0] == '/') {
		if (strstr(link, path->path) == link) {
			const size_t pathLen = strlen(path->path), linkLen = strlen(link);
			char *last;

			if (linkLen <= pathLen || (pathLen + 1 == linkLen && link[pathLen] == '/')) /* The same directory */
				return 0;

			/* Check if link is multiple levels down but allow trailing '/' on a single level down */
			if (((last = strchr(&link[pathLen + 1], '/'))) && last != &link[strlen(link) - 1])
				return 0;

			return 1;
		}
		return 0;
	}

	/* No choice to but trust this is a relative path */
	return 1;
}

/**
 * Create a new directory listing
 * @param site The current site to create a directory listing of
 * @param uriPath The full uri path this directory listing is representing
 * @return New directory listing on success, otherwise NULL
 */
static HttpSiteDirectoryListing *DirectoryListingCreate(const HttpSite *site, const char *uriPath) {
	HttpSiteDirectoryListing *self = calloc(1, sizeof(HttpSiteDirectoryListing));
	if (self) {
		self->site = site;
		if (uriPath) {
			if ((self->fullUri = malloc(strlen(uriPath) + 1)))
				strcpy(self->fullUri, uriPath);
			else {
				free(self);
				return NULL;
			}
		}
	}
	return self;
}

/**
 * Add new DirectoryEntry to the directory listing
 * @param self The directory listing to add to
 * @param name The name of the directory listing
 * @return NULL on success, user-friendly error message otherwise
 */
static char *DirectoryListingAdd(HttpSiteDirectoryListing *self, const char *name) {
	char *n = malloc(strlen(name) + 1);
	if (!n)
		return strerror(errno);

	strcpy(n, name);
	if (!self->entry) {
		if (!((self->entry = malloc(sizeof(SiteFileMeta))))) {
			free(n);
			return strerror(errno);
		}
	} else {
		void *tmp = realloc(self->entry, sizeof(SiteFileMeta) * (self->len + 1));
		if (tmp)
			self->entry = tmp;
		else {
			free(n);
			return strerror(errno);
		}
	}

	self->entry[self->len].name = n, ++self->len;
	return NULL;
}

/**
 * Set the time that the directory listing was made. This can be used later to prevent needlessly requesting information over the network
 * @param self The DirectoryListing to update the time of
 */
static void DirectoryListingSetReloadDate(HttpSiteDirectoryListing *self) {
	self->asOf = time(NULL);
}

/**
 * Free all allocations inside an Http Sites directory listing
 * @param self The directory listing to free all elements inside of
 * @remark If the directory listing is allocated on the heap then always run this function before freeing the directory listing itself
 */
static void DirectoryListingClear(HttpSiteDirectoryListing *self) {
	if (self->entry) {
		size_t i;
		for (i = 0; i < self->len; ++i) {
			if (self->entry[i].name)
				free(self->entry[i].name);
		}

		free(self->entry), self->entry = NULL;
	}

	if (self->fullUri)
		free(self->fullUri), self->fullUri = NULL;

	self->len = self->idx = self->asOf = 0;
}

/**
 * Return a new string that contains and omits the last '/' found in the uri link path
 * @param link The link used on that instance of LinkPathIsDirectSub
 * @return Formatted subdirectory string on success, otherwise NULL
 * @remark Check that 'link' is compatible with LinkPathIsDirectSub() before calling this function
 * @remark Returned string should be freed before leaving scope
 */
static inline char *LinkPathConvertToRelativeSubdirectory(const char *link) {
	const char *p, *i = p = link;
	char *r;

	/* Get last not tailing '/' */
	while (*i != '\0') {
		if (*i == '/') {
			switch (i[1]) {
				case '\0':
				case '/':
					break;
				default:
					p = &i[1];
					break;
			}
		}
		++i;
	}

	if ((r = malloc(strlen(p) + 1)))
		strcpy(r, p);

	return r;
}

/**
 * Fast-forward socket stream to the next instance of element or the end of stream
 * @param self HttpSite to forward the socket of
 * @param element Element to find
 * @remark Use with care, TCP sockets cannot be rewound, everything before the element will be lost
 * if there's no element then everything will be lost.
 */
static inline SOCK_BUF_TYPE FastForwardToElement(HttpSite *self, const char *element) {
	SOCK_BUF_TYPE totalBytes = 0;
	const size_t s = strlen(element);
	char *e = malloc(s + 3);

	if (!e)
		return -1;

	e[0] = '<', memcpy(&e[1], element, s), e[s + 1] = '\0';
	if (recvBufferFindAndDitch(&self->socket, e, strlen(e), &totalBytes)) {
		free(e);
		return -1;
	}

	free(e);
	return totalBytes;
}

/**
 * Make sure the end of this XML element is in the buffer before continuing
 * @param self HttpSite to find the end element tag in
 * @param element The element to find the end tag of
 * @return NULL on success, user-friendly error message otherwise
 */
#pragma clang diagnostic push
#pragma ide diagnostic ignored "ConstantParameter"
static inline const char *BufferToEndElement(HttpSite *self, const char *element) {
#pragma clang diagnostic pop
	const char *r;
	char *e;
	const size_t s = strlen(element);

	if (!((e = malloc(s + 4))))
		return strerror(errno);

	e[0] = '<', e[1] = '/', memcpy(&e[2], element, s), e[s + 2] = '>', e[s + 3] = '\0';
	r = recvBufferFindAndFetch(&self->socket, e, strlen(e), 2048);
	free(e);

	return r;
}

/**
 * Fast-forward socket stream to after the next instance of element or the end of stream
 * @param self HttpSite to forward the socket of
 * @param element Element to find and jump over
 * @remark Use with care, TCP sockets cannot be rewound, everything before the element will be lost
 * if there's no element or the nothing after the element then everything will be lost.
 */
static inline SOCK_BUF_TYPE FastForwardOverElement(HttpSite *self, const char *element) {
	SOCK_BUF_TYPE r;
	char buf[2048] = {0}, *found;

	r = FastForwardToElement(self, element);
	recvBufferFetch(&self->socket, buf, 0, 2047);

	if ((found = XmlExtractElement(buf, element))) {
		const size_t len = strlen(found);
		free(found), recvBufferDitch(&self->socket, (PlatformFileOffset) len);
		r += len;
	}

	return r;
}

/**
 * Extract the links from an 'a' element containing a 'href' attribute
 * @param self The current site to get the next link from
 * @param written The length of the HTML body if known
 * @return The value of the next <a href> in the scope if there is one, otherwise NULL
 * @remark Returned string should be freed before leaving scope
 */
static inline char *HtmlExtractNextLink(HttpSite *self, size_t *written) {
	const char *element = "a";
	char *a, *e, *v, buf[2048] = {0};
	*written += FastForwardToElement(self, element);
	if (BufferToEndElement(self, element))
		return NULL;

	if (!recvBufferFetch(&self->socket, buf, 0, 2048) && ((e = XmlFindElement(buf, "a"))) &&
	    ((a = XmlFindAttribute(e, "href")))) {
		if ((v = XmlExtractAttributeValue(a))) {
			*written += FastForwardOverElement(self, "a");
			return v;
		}
	}

	return NULL;
}

/**
 * Get the content length header if applicable
 * @param header The header to search for content length of
 * @param headerResponse The response metadata to update with the parsed content length
 * @return NULL on success, user-friendly error message otherwise
 */
static inline const char *HttpGetContentLength(const char *header, HttpResponseHeader *headerResponse) {
	const char *e;
	char *value = NULL, *i;
	PlatformFileOffset max = 0, length = 0;
	size_t bits;

	e = ioHttpResponseHeaderFind(header, "content-length", &value);
	if (e == ErrHeaderNotFound)
		return NULL;
	if (e)
		return e;

	for (bits = 1; bits < sizeof(PlatformFileOffset) * CHAR_BIT; ++bits)
		max = max * 2 + 1;

	if (!value[0]) {
		free(value);
		return ErrContentLengthValueContainsNonDigitCharacters;
	}

	for (i = value; *i; ++i) {
		int digit;
		if (!isdigit((unsigned char) *i)) {
			free(value);
			return ErrContentLengthValueContainsNonDigitCharacters;
		}

		digit = *i - '0';
		if (length > (max - digit) / 10) {
			free(value);
			return ErrContentLengthValueCausedBufferOverflow;
		}

		length = length * 10 + digit;
	}

	free(value);
	headerResponse->length = length;
	headerResponse->hasLength = 1;
	return NULL;
}

/**
 * Parse an unsigned decimal HTTP range offset
 * @param cursor In-Out: The current position in the header value
 * @param offset Out: The parsed offset
 * @return Non-zero if the value is valid, zero otherwise
 */
static inline char HttpContentRangeOffset(const char **cursor, PlatformFileOffset *offset) {
	PlatformFileOffset max = 0, value = 0;
	size_t bits;

	for (bits = 1; bits < sizeof(PlatformFileOffset) * CHAR_BIT; ++bits)
		max = max * 2 + 1;

	if (!isdigit((unsigned char) **cursor))
		return 0;

	do {
		const int digit = **cursor - '0';
		if (value > (max - digit) / 10)
			return 0;

		value = value * 10 + digit;
		++*cursor;
	} while (isdigit((unsigned char) **cursor));

	*offset = value;
	return 1;
}

/**
 * Validate that a response describes the full byte range requested from offset zero
 * @param header The response headers
 * @param headerResponse The parsed response metadata
 * @return NULL for a valid full-range response, user-friendly error otherwise
 */
static inline const char *HttpValidateFullContentRange(const char *header, HttpResponseHeader *headerResponse) {
	const char *e, *cursor;
	char *value = NULL;
	PlatformFileOffset start, end, total = 0, max = 0;
	size_t bits;
	char hasTotal;

	e = ioHttpResponseHeaderFind(header, "Content-Range", &value);
	if (e == ErrHeaderNotFound)
		return ErrServerReplyNotAcceptable;
	if (e)
		return e;

	if (strlen(value) < 6 || toupper((unsigned char) value[0]) != 'B' ||
	    toupper((unsigned char) value[1]) != 'Y' || toupper((unsigned char) value[2]) != 'T' ||
	    toupper((unsigned char) value[3]) != 'E' || toupper((unsigned char) value[4]) != 'S' || value[5] != ' ') {
		free(value);
		return ErrServerReplyNotAcceptable;
	}

	cursor = &value[6];
	if (!HttpContentRangeOffset(&cursor, &start) || *cursor != '-') {
		free(value);
		return ErrServerReplyNotAcceptable;
	}
	++cursor;
	if (!HttpContentRangeOffset(&cursor, &end) || *cursor != '/') {
		free(value);
		return ErrServerReplyNotAcceptable;
	}
	++cursor;

	if (*cursor == '*')
		hasTotal = 0, ++cursor;
	else if (HttpContentRangeOffset(&cursor, &total))
		hasTotal = 1;
	else {
		free(value);
		return ErrServerReplyNotAcceptable;
	}

	for (bits = 1; bits < sizeof(PlatformFileOffset) * CHAR_BIT; ++bits)
		max = max * 2 + 1;

	if (*cursor || start != 0 || end == max || (hasTotal && (total == 0 || end + 1 != total)) ||
	    (headerResponse->hasLength && headerResponse->length != end + 1)) {
		free(value);
		return ErrServerReplyNotAcceptable;
	}

	if (!headerResponse->hasLength && !(headerResponse->protocol & HTTP_CHUCKED_MODE))
		headerResponse->length = end + 1, headerResponse->hasLength = 1;

	free(value);
	return NULL;
}

/**
 * Populate the header response with any and all found headers
 * @param header The header response received from the remote
 * @param headerResponse The response header populated with whatever is found
 */
static inline const char *HeadersPopulate(const char *header, HttpResponseHeader *headerResponse) {
	const char *e;
	char *v = NULL;

	e = ioHttpResponseHeaderFind(header, "Transfer-Encoding", &v);
	if (!e) {
		if (platformStringFindWord(v, "Chunked"))
			headerResponse->protocol |= HTTP_CHUCKED_MODE;
		else {
			free(v);
			return "Unsupported HTTP transfer encoding";
		}
		free(v);
	} else if (e != ErrHeaderNotFound || ((e = HttpGetContentLength(header, headerResponse))))
		return e;

	e = ioHttpResponseHeaderFind(header, "Last-Modified", &v);
	if (!e) {
		if (!headerResponse->modifiedDate)
			headerResponse->modifiedDate = calloc(1, sizeof(PlatformTimeStruct));

		if (headerResponse->modifiedDate)
			platformTimeGetFromHttpStr(v, headerResponse->modifiedDate);
		free(v);
	} else if (e != ErrHeaderNotFound)
		return e;

	e = ioHttpResponseHeaderFind(header, "Content-Disposition", &v);
	if (!e) {
		char *p = platformStringFindNeedle(v, "attachment");
		if (p) { /* Make sure "attachment" is not part of the filename */
			char *f = platformStringFindNeedle(v, "filename");
			if (!f || f > p)
				headerResponse->protocol |= HTTP_CONTENT_ATTACHMENT, p = f;
			else
				p = NULL;
		} else if ((p = platformStringFindNeedle(v, "filename"))) /* This is not spec but intention is clear enough */
			headerResponse->protocol |= HTTP_CONTENT_ATTACHMENT;

		if (p) { /* 'filename=' is only valid before attachment (or in the absence of it) */
			if ((p = strchr(p, '='))) {
				size_t len;

				++p;
				while (*p == ' ')
					++p;

				if (*p == '"') {
					const char c = *p;
					char *t = &p[1];

					while (*t != '\0') {
						if (*t == c) {
							if (t[1] == c) {
								t = &t[2]; /* Skip an escape double quote ("") */
								continue;
							}
							*t = '\0';
							break;
						}
						++t;
					}
				}

				len = strlen(&p[1]);

				if (len && ((headerResponse->fileName = malloc(len + 1))))
					strcpy(headerResponse->fileName, &p[1]);
			}
		}
		free(v);
	} else if (e != ErrHeaderNotFound)
		return e;

	return NULL;
}

/**
 * Check and compare header metadata of this request against local files, setup site to receive files if necessary
 * @param self The Site to compute headers for
 * @param headerResponse The header to compute from
 * @param mode The mode this header is responding to
 */
static inline void HeadersCompute(HttpSite *self, const HttpResponseHeader *headerResponse, const char *mode) {
	if (toupper(mode[0]) == 'G' && toupper(mode[1]) == 'E' && toupper(mode[2]) == 'T') {
		if (headerResponse->protocol & HTTP_CHUCKED_MODE)
			recvBufferSetLengthChunk(&self->socket);
		else if (headerResponse->hasLength) {
			if (headerResponse->length == self->socket.len)
				recvBufferSetLengthComplete(&self->socket);
			else {
				/* Add any existing buffer that was picked up with the header */
				recvBufferSetLengthKnown(&self->socket, headerResponse->length);
				self->socket.length.known.escape = (PlatformFileOffset) self->socket.len;
			}
		} else
			recvBufferSetLengthEof(&self->socket);
	} else
		recvBufferSetLengthComplete(&self->socket);
}

/**
 * Free internal structures of a header
 * @param headerResponse The header to free the internals of
 * @remark If the header was allocated on the heap it will still need to be freed
 */
static inline void HeadersFree(const HttpResponseHeader *headerResponse) {
	if (headerResponse->modifiedDate)
		free(headerResponse->modifiedDate);

	if (headerResponse->fileName)
		free(headerResponse->fileName);
}

/**
 * Generate a host request header
 * @param self
 * @param details The hostname to generate for
 * @return A host request header to use on success, otherwise NULL
 */
static inline const char *GenerateHostHeader(char **self, const UriDetails *details) {
	size_t len = 8; /* Host: \r\n */
	char *tmp;
	if (!details->host)
		return "No host information";

	len += strlen(details->host);
	if (!((tmp = malloc(len + 1))))
		return strerror(errno);

	sprintf(tmp, "Host: %s" HTTP_EOL, details->host);
	return platformHeapStringAppendAndFree(self, tmp);
}

/**
 * Generate a keep alive request header
 * @param self The header string to concatenate onto the end of
 * @return NULL on success, user-friendly error message otherwise
 */
static inline const char *GenerateConnectionHeader(char **self) {
	const char *h = "Connection: Keep-Alive" HTTP_EOL;
	return platformHeapStringAppend(self, h);
}

#pragma endregion

int httpSiteSchemeWorkingDirectorySet(HttpSite *self, const char *path) {
	char *newPath, *newUri, *header, *scheme, *response, *send;
	UriDetails details = uriDetailsNewFrom(self->fullUri);

	if (!details.path)
		details.path = malloc(2), details.path[0] = '/', details.path[1] = '\0';

	if (!((newPath = uriPathAbsoluteAppend(details.path, path)))) {
		uriDetailsFree(&details);
		errno = EFAULT;
		return -1;
	}

	if (!((send = ioHttpRequestGenerateHead(newPath, NULL)))) {
		uriDetailsFree(&details), free(newPath);
		return -1;
	}

	if (recvBufferSend(&self->socket, send, strlen(send), 0)) {
		uriDetailsFree(&details), free(newPath), free(send);
		return -1;
	}

	free(send), header = NULL;

	if (ioHttpResponseHeaderRead(&self->socket, &header)) {
		uriDetailsFree(&details), free(newPath);
		return -1;
	}

	if (ioHttpResponseHeaderEssential(header, &scheme, &response)) {
		uriDetailsFree(&details), free(newPath), free(header);
		return -1;
	}

	if (!HttpResponseOk(response)) {
		errno = HttpResponseToSystemError(response);
		uriDetailsFree(&details), free(newPath), free(header), free(scheme);
		return 1;
	}

	if (!HttpResponseIsDir(header)) {
		uriDetailsFree(&details), free(newPath), free(header), free(scheme);
		errno = ENOTDIR;
		return 1;
	}

	free(header), free(scheme);

	if (details.path)
		free(details.path);

	details.path = newPath;

	if (!((newUri = uriDetailsCreateString(&details)))) {
		uriDetailsFree(&details);
		return -1;
	}

	uriDetailsFree(&details);

	free(self->fullUri), self->fullUri = newUri;

	return 0;
}

void httpSiteSchemeFree(HttpSite *self) {
	if (self->fullUri)
		free(self->fullUri);

	if (self->file)
		httpSiteSchemeFileClose(self);

	recvBufferClear(&self->socket);
}

char *httpSiteSchemeWorkingDirectoryGet(const HttpSite *self) {
	return self->fullUri;
}

const char *httpSiteSchemeNew(HttpSite *self, const char *path) {
	UriDetails details;
	const char *err;
	char *header, *scheme, *response, *send;

	if (!path) {
		self->socket.serverSocket = INVALID_SOCKET, self->fullUri = NULL;
		memset(&self->address, 0, sizeof(SocketAddress));
		return ErrNoUriSpecified;
	}

	details = uriDetailsNewFrom(path);

	if (!details.path && ((details.path = malloc(2))))
		details.path[0] = '/', details.path[1] = '\0';

	if ((err = recvBufferNewFromUriDetails(&self->socket, &details, 0)))
		goto httpSiteSchemeNew_abort;

	header = NULL, GenerateHostHeader(&header, &details), GenerateConnectionHeader(&header);
	send = ioHttpRequestGenerateHead(details.path, header);

	if (header)
		free(header), header = NULL;

	if (!send) {
		err = strerror(errno);
		goto httpSiteSchemeNew_abort;
	}

	scheme = response = NULL;

	if ((err = recvBufferSend(&self->socket, send, strlen(send), 0))) {
		free(send);
		goto httpSiteSchemeNew_closeSocketAndAbort;
	}

	free(send);

	if (((err = ioHttpResponseHeaderRead(&self->socket, &header))) ||
	    ((err = ioHttpResponseHeaderEssential(header, &scheme, &response))))
		goto httpSiteSchemeNew_closeSocketAndAbort;

	if (!HttpResponseOk(response)) {
		err = ErrServerReplyNotAcceptable;
		goto httpSiteSchemeNew_closeSocketAndAbort;
	}

	if (HttpResponseIsDir(header))
		self->fullUri = uriDetailsCreateString(&details);

	uriDetailsFree(&details);

	if (header)
		free(header);

	if (scheme)
		free(scheme);

	return NULL;

httpSiteSchemeNew_closeSocketAndAbort:
	if (self->socket.serverSocket == INVALID_SOCKET)
		CLOSE_SOCKET(self->socket.serverSocket);

	if (header)
		free(header);

	if (scheme)
		free(scheme);

httpSiteSchemeNew_abort:
	uriDetailsFree(&details);

	return err;
}

void httpSiteSchemeDirectoryListingClose(void *listing) {
	DirectoryListingClear(listing), free(listing);
}

const char *httpSiteSchemeDirectoryListingEntryStat(const void *listing, const void *entry, SiteFileMeta *meta) {
	const HttpSiteDirectoryListing *l = listing;
	const SiteFileMeta *e = entry;

	char *entryPath, *request, *response, *scheme, *status;
	const char *err;
	HttpResponseHeader header;
	UriDetails details;

	details = uriDetailsNewFrom(l->fullUri);
	if (!details.path) {
		uriDetailsFree(&details);
		return ErrUriWasNotUnderstood;
	}

	if (!((entryPath = malloc(strlen(details.path) + strlen(e->name) + 2)))) {
		uriDetailsFree(&details);
		return strerror(errno);
	}

	uriPathCombine(entryPath, details.path, e->name), uriDetailsFree(&details);
	if (!((request = ioHttpRequestGenerateHead(entryPath, NULL)))) {
		free(entryPath);
		return strerror(errno);
	}

	if (recvBufferSend((RecvBuffer *) &l->site->socket, request, strlen(request), 0)) {
		free(request), free(entryPath);
		return strerror(platformSocketGetLastError());
	}

	free(request);
	if (ioHttpResponseHeaderRead((RecvBuffer *) &l->site->socket, &response)) {
		free(entryPath);
		return strerror(platformSocketGetLastError());
	}

	if (ioHttpResponseHeaderEssential(response, &scheme, &status) || !HttpResponseOk(status)) {
		free(response), free(scheme), free(entryPath);
		return ErrServerReplyNotAcceptable;
	}

	memset(&header, 0, sizeof(HttpResponseHeader));
	if ((err = HeadersPopulate(response, &header))) {
		free(response), free(scheme), free(entryPath), HeadersFree(&header);
		return err;
	}
	free(response), free(scheme);

	/* Assuming HTTP path without a Content-Disposition filename isn't intended to be a downloadable file */
	meta->type = header.fileName ? SITE_FILE_TYPE_FILE : SITE_FILE_TYPE_DIRECTORY;
	meta->length = header.length;
	meta->path = entryPath;

	if (header.modifiedDate) {
		if ((meta->modifiedDate = malloc(sizeof(PlatformTimeStruct))))
			memcpy(meta->modifiedDate, header.modifiedDate, sizeof(PlatformTimeStruct));
	} else
		meta->modifiedDate = NULL;

	if (header.fileName)
		meta->name = malloc(strlen(header.fileName) + 1), strcpy(meta->name, header.fileName);
	else
		meta->name = uriPathLast(entryPath);

	HeadersFree(&header);
	return NULL;
}

void *httpSiteSchemeDirectoryListingOpen(HttpSite *self, const char *path) {
	size_t write = 0;
	char *absPath, *header = NULL, *request, *response, *scheme, *file;
	UriDetails details;
	HttpResponseHeader headerResponse = {0};
	HttpSiteDirectoryListing *directoryListing;

	if (!self->fullUri)
		return NULL;

	details = uriDetailsNewFrom(self->fullUri);
	scheme = request = response = NULL;

	if (!details.path || !((absPath = uriPathAbsoluteAppend(details.path, path))))
		goto httpSiteOpenDirectoryListing_abort1;

	if (GenerateHostHeader(&scheme, &details) || GenerateConnectionHeader(&scheme))
		goto httpSiteOpenDirectoryListing_abort3;

	if (!((request = ioHttpRequestGenerateGet(absPath, scheme))))
		goto httpSiteOpenDirectoryListing_abort3;

	free(scheme);
	recvBufferClear(&self->socket);

	if (recvBufferSend(&self->socket, request, strlen(request), 0))
		goto httpSiteOpenDirectoryListing_abort2;

	free(request), request = NULL, scheme = NULL;

	if (ioHttpResponseHeaderRead(&self->socket, &header))
		goto httpSiteOpenDirectoryListing_abort3;

	if (ioHttpResponseHeaderEssential(header, &scheme, &response) || !HttpResponseOk(response))
		goto httpSiteOpenDirectoryListing_abort3;

	if (HeadersPopulate(header, &headerResponse))
		goto httpSiteOpenDirectoryListing_abort3;

	HeadersCompute(self, &headerResponse, "GET");
	HeadersFree(&headerResponse);

	free(header), free(scheme);

	write += FastForwardToElement(self, "body");
	write += FastForwardOverElement(self, "body");

	if (!((directoryListing = DirectoryListingCreate(self, absPath)))) {
		free(absPath), uriDetailsFree(&details);
		return NULL;
	}

	if (details.path)
		free(details.path);

	details.path = absPath;

	while ((file = HtmlExtractNextLink(self, &write))) {
		char *q = strchr(file, '?');
		if (q) {
			*q = '\0';

			if (!strlen(file)) {
				free(file);
				continue;
			}
		}

		if (LinkPathIsDirectSub(&details, file)) {
			char *n = LinkPathConvertToRelativeSubdirectory(file);
			free(file);
			if (n) {
				const size_t pLen = strlen(n);
				char *p;

				/* Strip trailing spaces */
				while ((p = strrchr(n, '/')))
					p[0] = '\0';

				hexConvertStringToAscii(n);
				if (strlen(n) < pLen) {
					char *tmp = realloc(n, strlen(n) + 1);
					if (tmp)
						n = tmp;
				}

				DirectoryListingAdd(directoryListing, n), free(n);
			}
		} else
			free(file);
	}

	uriDetailsFree(&details);
	DirectoryListingSetReloadDate(directoryListing);

	if (!directoryListing->len)
		httpSiteSchemeDirectoryListingClose(directoryListing), directoryListing = NULL;

	recvBufferClear(&self->socket);

	return directoryListing;

httpSiteOpenDirectoryListing_abort3:
	HeadersFree(&headerResponse);
	if (scheme)
		free(scheme);

	free(header);
httpSiteOpenDirectoryListing_abort2:
	if (request)
		free(request);

	free(absPath);

httpSiteOpenDirectoryListing_abort1:
	uriDetailsFree(&details);
	recvBufferClear(&self->socket);

	return NULL;
}

void *httpSiteSchemeDirectoryListingRead(void *listing) {
	HttpSiteDirectoryListing *l = listing;
	SiteFileMeta *e;

	if (l->idx < l->len) {
		if ((e = malloc(sizeof(SiteFileMeta)))) {
			if (!((e->name = malloc(strlen(l->entry[l->idx].name) + 1)))) {
				free(e);
				return NULL;
			}

			strcpy(e->name, l->entry[l->idx].name);
			e->type = SITE_FILE_TYPE_UNKNOWN, e->modifiedDate = NULL, e->path = NULL, ++l->idx;
			return e;
		}
	}

	return NULL;
}

void httpSiteSchemeFileClose(HttpSite *self) {
	if (self->file) {
		if (self->file->fullUri) {
			if (self->file->meta.path != self->file->fullUri)
				free(self->file->fullUri);
		}

		siteFileMetaFree(&self->file->meta);
		free(self->file), self->file = NULL;
	}
}

int httpSiteSchemeFileAtEnd(const HttpSite *self) {
	if (!(self->socket.options & (RECV_BUFFER_DATA_LENGTH_CHUNK | RECV_BUFFER_DATA_LENGTH_KNOWN |
	                              RECV_BUFFER_DATA_LENGTH_COMPLETE | RECV_BUFFER_DATA_LENGTH_EOF)))
		return -1;

	if (self->socket.options & RECV_BUFFER_DATA_LENGTH_COMPLETE && !self->socket.len)
		return 1;

	if (self->socket.options & RECV_BUFFER_DATA_LENGTH_EOF)
		return -1;

	return 0;
}

SOCK_BUF_TYPE httpSiteSchemeFileRead(HttpSite *self, char *buffer, const SOCK_BUF_TYPE size) {
	SOCK_BUF_TYPE bufferSize;

	/* Determine if the requested size buffer is feasible */
	if (self->socket.len < (size_t) size) {
		const char *e;

		/* Try to get some more */
		if (((e = recvBufferAppend(&self->socket, size - self->socket.len))) && e != ErrRequestCompleted)
			return -1;

		bufferSize = self->socket.len > (size_t) size ? size : self->socket.len;
	} else
		bufferSize = size;

	/* Copy and ditch */
	if (bufferSize) {
		memcpy(buffer, self->socket.buffer, bufferSize);
		recvBufferDitch(&self->socket, (PlatformFileOffset) bufferSize);
	}

	/* Bytes copied */
	return bufferSize;
}

SiteFileMeta *httpSiteSchemeStatOpenMeta(HttpSite *self, const char *path) {
	SiteFileMeta *meta;
	UriDetails d = uriDetailsNewFrom(self->fullUri);
	HttpResponseHeader headerResponse = {0};
	char *resolvedPath, *request, *response, *scheme = NULL, *header;

	if (!((meta = calloc(1, sizeof(SiteFileMeta)))))
		return NULL;

	if (d.path) {
		resolvedPath = uriPathAbsoluteAppend(d.path, path);
		if (!resolvedPath || GenerateHostHeader(&scheme, &d) || GenerateConnectionHeader(&scheme)) {
			free(resolvedPath), free(scheme), uriDetailsFree(&d), free(meta);
			return NULL;
		}
		uriDetailsFree(&d);
	} else {
		uriDetailsFree(&d), free(meta);
		return NULL;
	}

	if (!((request = ioHttpRequestGenerateGet(resolvedPath, scheme)))) {
		free(resolvedPath), free(scheme), free(meta);
		return NULL;
	}

	free(scheme), recvBufferClear(&self->socket);
	if (recvBufferSend(&self->socket, request, strlen(request), 0)) {
		free(request), free(resolvedPath), free(meta);
		return NULL;
	}

	free(request), request = NULL, scheme = NULL;
	if (ioHttpResponseHeaderRead(&self->socket, &header)) {
		free(resolvedPath), free(meta);
		return NULL;
	}

	if (ioHttpResponseHeaderEssential(header, &scheme, &response)) {
		free(header), free(resolvedPath), free(meta);
		return NULL;
	}
	if (!HttpResponseOk(response)) {
		free(header), free(scheme), free(resolvedPath), free(meta);
		return NULL;
	}

	if (HeadersPopulate(header, &headerResponse)) {
		free(header), free(scheme), free(resolvedPath), free(meta), HeadersFree(&headerResponse);
		return NULL;
	}

	free(header), free(scheme);
	HeadersCompute(self, &headerResponse, "HEAD");

	meta->type = headerResponse.fileName ? SITE_FILE_TYPE_FILE : SITE_FILE_TYPE_DIRECTORY;
	meta->length = headerResponse.length;

	if (headerResponse.modifiedDate)
		meta->modifiedDate = headerResponse.modifiedDate, headerResponse.modifiedDate = NULL;

	meta->path = resolvedPath, meta->name = uriPathLast(resolvedPath);
	if (!meta->name) {
		/* There MUST be a name in a SiteFileMeta */
		if (headerResponse.fileName)
			meta->name = headerResponse.fileName, headerResponse.fileName = NULL;
		else {
			free(resolvedPath), HeadersFree(&headerResponse), free(meta);
			return NULL;
		}
	} else if (headerResponse.fileName && strcmp(meta->name, headerResponse.fileName) != 0) {
		if (meta->name < meta->path || meta->name > &meta->path[strlen(meta->path) + 1])
			free(meta->name);

		meta->name = headerResponse.fileName, headerResponse.fileName = NULL;
	}

	HeadersFree(&headerResponse);
	return meta;
}

const char *httpSiteSchemeFileOpenRead(HttpSite *self, const char *path, const PlatformFileOffset start, const PlatformFileOffset end) {
	const char *e;
	UriDetails d = uriDetailsNewFrom(self->fullUri);
	HttpResponseHeader headerResponse = {0};
	char *resolvedPath, *request, *response, *scheme = NULL, *header;
	const PlatformFileOffset fullRange = start == -1 && end == -1;

	if (d.path) {
		resolvedPath = uriPathAbsoluteAppend(d.path, path);
		if (!resolvedPath) {
			uriDetailsFree(&d);
			return strerror(errno);
		}
		if (((e = GenerateHostHeader(&scheme, &d))) || ((e = GenerateConnectionHeader(&scheme)))) {
			free(resolvedPath), free(scheme), uriDetailsFree(&d);
			return e;
		}
		uriDetailsFree(&d);
	} else {
		uriDetailsFree(&d);
		return ErrUriWasNotUnderstood;
	}

	/* TODO: honor explicitly requested start/end offsets. */
	if (fullRange && ((e = platformHeapStringAppend(&scheme, "Range: bytes=0-" HTTP_EOL)))) {
		free(resolvedPath), free(scheme);
		return e;
	}

	if (!((request = ioHttpRequestGenerateGet(resolvedPath, scheme)))) {
		free(resolvedPath), free(scheme);
		return strerror(errno);
	}

	free(scheme);
	recvBufferClear(&self->socket);

	if ((e = recvBufferSend(&self->socket, request, strlen(request), 0))) {
		free(request), free(resolvedPath);
		return e;
	}

	free(request), request = NULL, scheme = NULL;

	if ((e = ioHttpResponseHeaderRead(&self->socket, &header))) {
		free(resolvedPath);
		return e;
	}

	if ((e = ioHttpResponseHeaderEssential(header, &scheme, &response))) {
		free(header), free(resolvedPath);
		return e;
	}
	if ((fullRange && (response[0] != '2' || response[1] != '0' || response[2] != '6')) ||
	    (!fullRange && !HttpResponseOk(response))) {
		free(header), free(scheme), free(resolvedPath);
		return ErrServerReplyNotAcceptable;
	}

	/* TCP stream is now and at the beginning of the HTTP body */
	if ((e = HeadersPopulate(header, &headerResponse))) {
		free(header), free(scheme), free(resolvedPath), HeadersFree(&headerResponse);
		return e;
	}
	if (fullRange && ((e = HttpValidateFullContentRange(header, &headerResponse)))) {
		free(header), free(scheme), free(resolvedPath), HeadersFree(&headerResponse);
		return e;
	}

	free(header), free(scheme);
	HeadersCompute(self, &headerResponse, "GET");

	if (self->file)
		httpSiteSchemeFileClose(self);

	if (!((self->file = malloc(sizeof(HttpSiteOpenFile))))) {
		free(resolvedPath), HeadersFree(&headerResponse);
		return strerror(errno);
	}
	self->file->fullUri = resolvedPath; /* TODO: Duplicate data from FileSiteMeta deprecate ? */
	self->file->start = start;
	self->file->end = end;

	memset(&self->file->meta, 0, sizeof(SiteFileMeta));
	self->file->meta.path = resolvedPath;
	self->file->meta.type = headerResponse.protocol & HTTP_CONTENT_ATTACHMENT ? SITE_FILE_TYPE_FILE : SITE_FILE_TYPE_DIRECTORY;
	self->file->meta.length = headerResponse.length;
	self->file->meta.modifiedDate = headerResponse.modifiedDate, headerResponse.modifiedDate = NULL;

	if (headerResponse.fileName) {
		/* If the name is identical to the end of the path then save some memory by using a pointer in path */
		char *p = uriPathLast(resolvedPath);
		if (p && p > resolvedPath && p < &resolvedPath[strlen(resolvedPath) + 1]
		    && strcmp(&p[1], headerResponse.fileName) == 0)
			self->file->meta.name = p;
		else {
			if (p && (p < resolvedPath || p > &resolvedPath[strlen(resolvedPath) + 1]))
				free(p);

			self->file->meta.name = headerResponse.fileName, headerResponse.fileName = NULL;
		}
	} else
		self->file->meta.name = uriPathLast(resolvedPath);

	HeadersFree(&headerResponse);

	return NULL;
}

#pragma clang diagnostic push
#pragma ide diagnostic ignored "UnusedParameter"
const char *httpSiteSchemeFileOpenWrite(const HttpSite *self, const char *path) {
	/* HTTP implementation is read only */
	(void)self, (void)path;

	return strerror(EACCES);
}

SOCK_BUF_TYPE httpSiteSchemeFileWrite(const HttpSite *self, const char *buffer, const SOCK_BUF_TYPE size) {
	/* HTTP implementation is read only */
	(void)self, (void)buffer, (void)size;

	errno = EBADF;
	return -1;
}
#pragma clang diagnostic pop
