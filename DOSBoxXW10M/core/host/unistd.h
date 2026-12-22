/* unistd.h -- minimal POSIX shim for the UWP build.
 *
 * A few core files include <unistd.h> unconditionally
 * (src/dosbox.cpp, src/dos/cdrom.cpp, src/cpu/dynamic_alloc_common.h).
 * MSVC/UWP has no such header; the declarations those files actually
 * rely on under WIN32 are provided by <io.h>/<direct.h> or not used.
 * This shim only needs to exist and pull in the MSVC equivalents.
 * It is found via the host include directory, which is first in the
 * include path (see dosbox-core.props).
 */
#ifndef DOSBOX_UWP_UNISTD_SHIM_H
#define DOSBOX_UWP_UNISTD_SHIM_H

#include <io.h>
#include <direct.h>
#include <process.h>

#ifndef STDIN_FILENO
#define STDIN_FILENO 0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2
#endif

#ifndef F_OK
#define F_OK 0
#define X_OK 1
#define W_OK 2
#define R_OK 4
#endif

#endif /* DOSBOX_UWP_UNISTD_SHIM_H */
