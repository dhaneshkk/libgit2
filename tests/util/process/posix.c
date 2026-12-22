#include "clar_libgit2.h"
#include "process.h"

#ifndef GIT_WIN32

#include <signal.h>
#include <sys/time.h>
#include <sys/wait.h>

static struct sigaction old_action;
static volatile sig_atomic_t signal_count;

static void on_alarm(int sig)
{
	GIT_UNUSED(sig);
	signal_count++;
}

static void set_timer(int usec)
{
	struct itimerval timer = {{0}};

	timer.it_interval.tv_usec = usec;
	timer.it_value.tv_usec = usec;

	cl_must_pass(setitimer(ITIMER_REAL, &timer, NULL));
}

static int count_descriptors(void)
{
	int fd, count = 0;

	for (fd = 0; fd < 256; fd++) {
		if (fcntl(fd, F_GETFD) >= 0)
			count++;
	}

	return count;
}

#endif

void test_process_posix__initialize(void)
{
#ifndef GIT_WIN32
	struct sigaction action;

	/* Deliberately omit `SA_RESTART` so that syscalls are interrupted. */
	memset(&action, 0, sizeof(action));
	action.sa_handler = on_alarm;
	sigemptyset(&action.sa_mask);

	signal_count = 0;
	cl_must_pass(sigaction(SIGALRM, &action, &old_action));
#endif
}

void test_process_posix__cleanup(void)
{
#ifndef GIT_WIN32
	set_timer(0);
	sigaction(SIGALRM, &old_action, NULL);
#endif
}

void test_process_posix__interrupted_read_and_wait(void)
{
#ifdef GIT_WIN32
	cl_skip();
#else
	const char *args[] = {
		"/bin/sh", "-c", "sleep 1; echo hello; exec >&-; sleep 1"
	};
	git_process *process;
	git_process_options opts = GIT_PROCESS_OPTIONS_INIT;
	git_process_result result = GIT_PROCESS_RESULT_INIT;
	git_str out = GIT_STR_INIT;
	char buf[32];
	ssize_t ret;

	opts.capture_out = 1;

	cl_git_pass(git_process_new(&process, args, ARRAY_SIZE(args), NULL, 0, &opts));
	cl_git_pass(git_process_start(process));

	set_timer(20000);

	while ((ret = git_process_read(process, buf, sizeof(buf))) > 0)
		cl_git_pass(git_str_put(&out, buf, ret));

	cl_assert_equal_i(0, (int)ret);
	cl_assert_equal_s("hello\n", out.ptr);

	cl_git_pass(git_process_wait(&result, process));
	cl_assert_equal_i(GIT_PROCESS_STATUS_NORMAL, result.status);
	cl_assert_equal_i(0, result.exitcode);
	cl_assert(signal_count > 0);

	git_process_close(process);
	git_process_free(process);
	git_str_dispose(&out);
#endif
}

void test_process_posix__interrupted_write(void)
{
#ifdef GIT_WIN32
	cl_skip();
#else
	const char *args[] = { "/bin/sh", "-c", "sleep 1; exec cat >/dev/null" };
	git_process *process;
	git_process_options opts = GIT_PROCESS_OPTIONS_INIT;
	git_process_result result = GIT_PROCESS_RESULT_INIT;
	size_t remain = 1024 * 1024;
	char *data, *pos;
	ssize_t ret;

	opts.capture_in = 1;

	cl_assert(data = git__calloc(1, remain));
	pos = data;

	cl_git_pass(git_process_new(&process, args, ARRAY_SIZE(args), NULL, 0, &opts));
	cl_git_pass(git_process_start(process));

	set_timer(20000);

	/* Larger than the pipe buffer, so this blocks until `cat` starts. */
	while (remain) {
		ret = git_process_write(process, pos, remain);
		cl_assert(ret > 0);

		pos += ret;
		remain -= ret;
	}

	cl_assert(signal_count > 0);
	set_timer(0);

	cl_git_pass(git_process_close_in(process));
	cl_git_pass(git_process_wait(&result, process));
	cl_assert_equal_i(GIT_PROCESS_STATUS_NORMAL, result.status);
	cl_assert_equal_i(0, result.exitcode);

	git_process_close(process);
	git_process_free(process);
	git__free(data);
#endif
}

void test_process_posix__failed_start_does_not_reap_other_children(void)
{
#ifdef GIT_WIN32
	cl_skip();
#else
	const char *args[] = { "true" };
	git_process *process;
	git_process_options opts = GIT_PROCESS_OPTIONS_INIT;
	siginfo_t info;
	pid_t other;
	int state;

	cl_must_pass(other = fork());

	if (!other)
		_exit(42);

	/* Wait until the other child has exited, but do not reap it. */
	cl_must_pass(waitid(P_PID, other, &info, WEXITED | WNOWAIT));

	/* Fail after forking, when changing directory in the child. */
	opts.cwd = "/a/b/z/y/not_found";

	cl_git_pass(git_process_new(&process, args, ARRAY_SIZE(args), NULL, 0, &opts));
	cl_git_fail(git_process_start(process));
	git_process_free(process);

	cl_assert_equal_i(other, waitpid(other, &state, 0));
	cl_assert(WIFEXITED(state));
	cl_assert_equal_i(42, WEXITSTATUS(state));
#endif
}

void test_process_posix__does_not_leak_descriptors(void)
{
#ifdef GIT_WIN32
	cl_skip();
#else
	const char *args[] = { "true" };
	git_process *process;
	git_process_options opts = GIT_PROCESS_OPTIONS_INIT;
	int before, after, i;

	opts.capture_in = 1;
	opts.capture_out = 1;
	opts.capture_err = 1;

	before = count_descriptors();

	for (i = 0; i < 5; i++) {
		cl_git_pass(git_process_new(&process, args, ARRAY_SIZE(args), NULL, 0, &opts));
		cl_git_pass(git_process_start(process));
		cl_git_pass(git_process_wait(NULL, process));
		git_process_close(process);
		git_process_free(process);
	}

	after = count_descriptors();
	cl_assert_equal_i(before, after);
#endif
}
