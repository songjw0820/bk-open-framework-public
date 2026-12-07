/* SPDX-License-Identifier: Apache-2.0 */
#ifndef BK_HOST_CHECK_H
#define BK_HOST_CHECK_H

#include <stdio.h>
#include <stdlib.h>

/* Always evaluated. assert() is removed by NDEBUG, which either fails the
 * host build (-Werror on variables used only inside the assertion) or turns
 * the test into a pass that checks nothing. */
#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "CHECK failed: %s (%s:%d)\n", #cond, __FILE__,   \
                    __LINE__);                                               \
            abort();                                                         \
        }                                                                    \
    } while (0)

#endif /* BK_HOST_CHECK_H */
