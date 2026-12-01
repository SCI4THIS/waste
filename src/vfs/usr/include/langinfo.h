#ifndef WASTE_LANGINFO_H
#define WASTE_LANGINFO_H

typedef int nl_item;

#define CODESET 1
#define D_T_FMT 2
#define D_FMT 3
#define T_FMT 4
#define RADIXCHAR 5
#define THOUSEP 6
#define YESEXPR 7
#define NOEXPR 8
#define ABMON_1 9
#define ABMON_2 10
#define ABMON_3 11
#define ABMON_4 12
#define ABMON_5 13
#define ABMON_6 14
#define ABMON_7 15
#define ABMON_8 16
#define ABMON_9 17
#define ABMON_10 18
#define ABMON_11 19
#define ABMON_12 20
#define ABMON_1 9
#define ABMON_2 10
#define ABMON_3 11
#define ABMON_4 12
#define ABMON_5 13
#define ABMON_6 14
#define ABMON_7 15
#define ABMON_8 16
#define ABMON_9 17
#define ABMON_10 18
#define ABMON_11 19
#define ABMON_12 20

#ifdef __cplusplus
extern "C" {
#endif
char *nl_langinfo(nl_item);
#ifdef __cplusplus
}
#endif

#endif
