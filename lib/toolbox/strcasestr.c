#include <string.h>
#include <strings.h>

char* strcasestr(const char* haystack, const char* needle) {
    const size_t length = strlen(needle);

    while(strncasecmp(haystack, needle, length) != 0) {
        if(*haystack == '\0') return NULL;
        haystack++;
    }

    return (char*)haystack;
}
