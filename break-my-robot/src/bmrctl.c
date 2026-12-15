/*
 * bmrctl.c - send one command to the supervisor.
 * QNX: name_open("bmr_supervisor") + MsgSend().
 *
 * usage: bmrctl flood <secs> | kill | freeze <secs> | poison
 */
#include "bmr.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifdef __QNX__
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#else
#include <sys/socket.h>
#include <sys/un.h>
#endif

int main(int argc, char **argv)
{
    bmr_msg_t m = { .type = BMR_MSG_TYPE };
    bmr_reply_t r;
    memset(&r, 0, sizeof r);
    if (argc < 2) goto usage;
    if      (!strcmp(argv[1], "flood"))  { m.cmd = BMR_CMD_FLOOD;  m.arg = argc > 2 ? atoi(argv[2]) : 5; }
    else if (!strcmp(argv[1], "kill"))   { m.cmd = BMR_CMD_KILL; }
    else if (!strcmp(argv[1], "freeze")) { m.cmd = BMR_CMD_FREEZE; m.arg = argc > 2 ? atoi(argv[2]) : 3; }
    else if (!strcmp(argv[1], "poison")) { m.cmd = BMR_CMD_POISON; }
    else goto usage;

#ifdef __QNX__
    int coid = name_open(BMR_SUPER_NAME, 0);
    if (coid == -1) { perror("name_open " BMR_SUPER_NAME); return 2; }
    if (MsgSend(coid, &m, sizeof m, &r, sizeof r) == -1) { perror("MsgSend"); return 2; }
    name_close(coid);
#else
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    strncpy(a.sun_path, BMR_SUPER_SOCK, sizeof a.sun_path - 1);
    if (fd < 0 || connect(fd, (struct sockaddr *)&a, sizeof a) != 0) { perror("connect"); return 2; }
    if (write(fd, &m, sizeof m) != sizeof m || read(fd, &r, sizeof r) != sizeof r) { perror("io"); return 2; }
    close(fd);
#endif
    printf("%s\n", r.text);
    return r.status ? 1 : 0;
usage:
    fprintf(stderr, "usage: bmrctl flood <secs> | kill | freeze <secs> | poison\n");
    return 64;
}
