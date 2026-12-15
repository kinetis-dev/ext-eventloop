dnl config.m4 for extension kinetis_eventloop

dnl EVENTLOOP_PROBE_BACKEND(name, macro, includes, body)
dnl The native backend in backend_<name>.c is built only if a program making
dnl the system calls it makes links: then <macro> is defined, the driver is
dnl added to EVENTLOOP_SOURCES and <name> to eventloop_backends. Probe in the order
dnl eventloop_native.c prefers the backends (epoll, kqueue, poll).
AC_DEFUN([EVENTLOOP_PROBE_BACKEND], [
  AC_CACHE_CHECK([whether the $1 backend can be built], [eventloop_cv_backend_$1],
    [AC_LINK_IFELSE([AC_LANG_PROGRAM($3, $4)],
      [eventloop_cv_backend_$1=yes],
      [eventloop_cv_backend_$1=no])])
  AS_VAR_IF([eventloop_cv_backend_$1], [yes], [
    AC_DEFINE([$2], [1], [Define to 1 to build the $1 native backend (backend_$1.c).])
    EVENTLOOP_SOURCES="$EVENTLOOP_SOURCES backend_$1.c"
    eventloop_backends="${eventloop_backends}$1 "
  ])
])

PHP_ARG_ENABLE([kinetis_eventloop],
  [whether to enable the Kinetis event loop],
  [AS_HELP_STRING([--enable-kinetis_eventloop],
    [Enable the Kinetis native event loop])], [no])

if test "$PHP_KINETIS_EVENTLOOP" != "no"; then
  dnl The fiber functions the loop calls directly (zend_fiber_start/resume/
  dnl suspend) are exported from PHP 8.4 on.
  AC_MSG_CHECKING([for PHP 8.4 or newer])
  eventloop_save_CPPFLAGS=$CPPFLAGS
  CPPFLAGS="$CPPFLAGS $INCLUDES"
  AC_COMPILE_IFELSE([AC_LANG_PROGRAM([[
#include "php_version.h"
#if PHP_VERSION_ID < 80400
# error PHP 8.4 or newer is required
#endif
]], [[]])], [
    CPPFLAGS=$eventloop_save_CPPFLAGS
    AC_MSG_RESULT([yes])
  ], [
    CPPFLAGS=$eventloop_save_CPPFLAGS
    AC_MSG_RESULT([no])
    AC_MSG_ERROR([ext-kinetis_eventloop requires PHP 8.4 or newer.])
  ])

  AC_DEFINE([HAVE_KINETIS_EVENTLOOP], [1], [Whether the Kinetis event loop extension is enabled])

  EVENTLOOP_SOURCES="kinetis_eventloop.c eventloop_driver.c eventloop_suspension.c eventloop_timer.c eventloop_native.c eventloop_stream_select.c eventloop_tracing.c"
  eventloop_backends=

  EVENTLOOP_PROBE_BACKEND([epoll], [EVENTLOOP_HAVE_EPOLL], [[
#include <sys/epoll.h>
]], [[
  struct epoll_event ev = {0};
  int fd = epoll_create1(EPOLL_CLOEXEC);

  ev.events = EPOLLIN | EPOLLOUT | EPOLLRDHUP;
  return epoll_ctl(fd, EPOLL_CTL_ADD, 0, &ev) | epoll_wait(fd, &ev, 1, 0);
]])

  EVENTLOOP_PROBE_BACKEND([kqueue], [EVENTLOOP_HAVE_KQUEUE], [[
#include <stddef.h>
#include <sys/types.h>
#include <sys/event.h>
#include <sys/time.h>
]], [[
  struct kevent change, result;
  struct timespec zero = {0, 0};
  int kq = kqueue();

  EV_SET(&change, 0, EVFILT_READ, EV_ADD | EV_RECEIPT, 0, 0, NULL);
  return kevent(kq, &change, 1, &result, 1, &zero);
]])

  EVENTLOOP_PROBE_BACKEND([poll], [EVENTLOOP_HAVE_POLL], [[
#include <poll.h>
]], [[
  struct pollfd pfd;

  pfd.fd = 0;
  pfd.events = POLLIN | POLLOUT;
  pfd.revents = 0;
  return poll(&pfd, (nfds_t)1, 0);
]])

  dnl select() is the fallback on every platform: always built, always last.
  EVENTLOOP_SOURCES="$EVENTLOOP_SOURCES backend_select.c"
  AC_MSG_CHECKING([for the native backends, in order of preference])
  AC_MSG_RESULT([${eventloop_backends}select])

  PHP_NEW_EXTENSION([kinetis_eventloop], [$EVENTLOOP_SOURCES], [$ext_shared],, [-DZEND_ENABLE_STATIC_TSRMLS_CACHE=1])
fi
