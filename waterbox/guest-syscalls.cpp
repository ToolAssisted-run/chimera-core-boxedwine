// Guest-only libc overrides for miniBox, plus miniBox's ready-made windows.
// SPDX-License-Identifier: GPL-2.0-or-later
#include <cerrno>
#include <cstring>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define WBX_WINDOWS_IMPLEMENTATION
#include <waterbox_windows.h>

extern "C" {

int mkdir(const char*, mode_t) { errno = EROFS; return -1; }
int rmdir(const char*) { errno = EROFS; return -1; }
int unlink(const char*) { errno = EROFS; return -1; }
int rename(const char*, const char*) { errno = EROFS; return -1; }
int chmod(const char*, mode_t) { errno = EROFS; return -1; }
int access(const char* path, int mode)
{
	if (mode & W_OK) { errno = EROFS; return -1; }
	struct stat st;
	return stat(path, &st);
}

int sched_getaffinity(pid_t, size_t cpusetsize, cpu_set_t* mask)
{
	if (!mask || cpusetsize < sizeof(unsigned long)) { errno = EINVAL; return -1; }
	memset(mask, 0, cpusetsize);
	CPU_SET(0, mask);
	return 0;
}
int sched_setaffinity(pid_t, size_t, const cpu_set_t*) { return 0; }
int pthread_setaffinity_np(pthread_t, size_t, const cpu_set_t*) { return 0; }
int pthread_getaffinity_np(pthread_t, size_t cpusetsize, cpu_set_t* mask) { return sched_getaffinity(0, cpusetsize, mask); }

int sigaction(int, const struct sigaction*, struct sigaction* old)
{
	if (old) { memset(old, 0, sizeof *old); old->sa_handler = SIG_DFL; }
	return 0;
}
sighandler_t signal(int, sighandler_t) { return SIG_DFL; }
int sigaltstack(const stack_t*, stack_t* old)
{
	if (old) { memset(old, 0, sizeof *old); old->ss_flags = SS_DISABLE; }
	return 0;
}

char* getcwd(char* buf, size_t size)
{
	if (!buf || size < 2) { errno = ERANGE; return nullptr; }
	buf[0] = '/';
	buf[1] = '\0';
	return buf;
}

float roundevenf(float x)
{
	if (!__builtin_isfinite(x) || x == 0.0f) return x;
	float ax = x < 0.0f ? -x : x;
	if (ax >= 8388608.0f) return x;
	float t = __builtin_truncf(ax);
	float diff = ax - t;
	if (diff > 0.5f || (diff == 0.5f && ((int)t & 1))) t += 1.0f;
	return x < 0.0f ? -t : t;
}

double roundeven(double x)
{
	if (!__builtin_isfinite(x) || x == 0.0) return x;
	double ax = x < 0.0 ? -x : x;
	if (ax >= 4503599627370496.0) return x;
	double t = __builtin_trunc(ax);
	double diff = ax - t;
	if (diff > 0.5 || (diff == 0.5 && ((long long)t & 1LL))) t += 1.0;
	return x < 0.0 ? -t : t;
}

} // extern "C"
