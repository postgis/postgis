#ifndef _CU_ANALYZER_H
#define _CU_ANALYZER_H 1

#ifdef __clang_analyzer__
#include <stdlib.h>

#define _CU_ANALYZER_FATAL(cond) \
	do \
	{ \
		if (!(cond)) \
			abort(); \
	} while (0)

#undef CU_ASSERT_FATAL
#define CU_ASSERT_FATAL(value) _CU_ANALYZER_FATAL((value))
#undef CU_ASSERT_TRUE_FATAL
#define CU_ASSERT_TRUE_FATAL(value) _CU_ANALYZER_FATAL((value))
#undef CU_ASSERT_FALSE_FATAL
#define CU_ASSERT_FALSE_FATAL(value) _CU_ANALYZER_FATAL(!(value))
#undef CU_ASSERT_PTR_NOT_NULL_FATAL
#define CU_ASSERT_PTR_NOT_NULL_FATAL(value) _CU_ANALYZER_FATAL((value) != NULL)
#undef CU_ASSERT_PTR_NULL_FATAL
#define CU_ASSERT_PTR_NULL_FATAL(value) _CU_ANALYZER_FATAL((value) == NULL)
#undef CU_ASSERT_EQUAL_FATAL
#define CU_ASSERT_EQUAL_FATAL(actual, expected) _CU_ANALYZER_FATAL((actual) == (expected))
#endif

#endif /* _CU_ANALYZER_H */
