/*
 * Small helpers shared by the tests: a scratch directory and its removal.
 *
 * Copyright (C) 2026 FujiNet Go contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef PMD85_TEST_UTIL_H
#define PMD85_TEST_UTIL_H

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#if defined(_WIN32)
#include <winsock2.h>   /* before <windows.h>, which would bring the old winsock */
#include <ws2tcpip.h>
#include <direct.h>
#include <io.h>
#include <process.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

/* A fresh directory under the system temp dir. 0 on success. */
static inline int test_mkdtemp(char *dst, size_t dstsz, const char *tag)
{
#if defined(_WIN32)
    char base[MAX_PATH];
    DWORD n = GetTempPathA((DWORD)sizeof base, base);
    if (n == 0 || n >= sizeof base) return -1;
    snprintf(dst, dstsz, "%s%s-%lu-%lu", base, tag,
             (unsigned long)_getpid(), (unsigned long)GetTickCount());
    return _mkdir(dst);
#else
    const char *tmp = getenv("TMPDIR");
    snprintf(dst, dstsz, "%s/%s-XXXXXX", (tmp && *tmp) ? tmp : "/tmp", tag);
    return mkdtemp(dst) ? 0 : -1;
#endif
}

static inline void test_rmtree(const char *path)
{
    DIR *d = opendir(path);
    struct dirent *e;
    if (!d) {
        remove(path);
        return;
    }
    while ((e = readdir(d)) != NULL) {
        char p[2048];
        struct stat st;
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        snprintf(p, sizeof p, "%s/%s", path, e->d_name);
        if (stat(p, &st) == 0 && S_ISDIR(st.st_mode))
            test_rmtree(p);
        else
            remove(p);
    }
    closedir(d);
#if defined(_WIN32)
    _rmdir(path);
#else
    rmdir(path);
#endif
}

/* Sockets for the network tests, the same on POSIX and Winsock: test_sock_t,
 * TEST_SOCK_BAD, test_sock_close, and test_net_init (Winsock's start-up, a
 * no-op elsewhere) before the first socket. */
#if defined(_WIN32)
typedef SOCKET test_sock_t;
#define TEST_SOCK_BAD INVALID_SOCKET
#define test_sock_close closesocket
static inline void test_net_init(void)
{
    static int done;
    WSADATA wsa;
    if (!done && WSAStartup(MAKEWORD(2, 2), &wsa) == 0) done = 1;
}
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
typedef int test_sock_t;
#define TEST_SOCK_BAD (-1)
#define test_sock_close close
static inline void test_net_init(void) {}
#endif

/* 1 if something accepts connections on 127.0.0.1:port. */
static inline int test_port_in_use(int port)
{
    struct sockaddr_in a;
    test_sock_t fd;
    int ok;
    test_net_init();
    fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd == TEST_SOCK_BAD) return 0;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ok = connect(fd, (struct sockaddr *)&a, sizeof a) == 0;
    test_sock_close(fd);
    return ok;
}

#endif /* PMD85_TEST_UTIL_H */
