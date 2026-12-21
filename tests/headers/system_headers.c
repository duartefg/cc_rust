// Headers whose structs use anonymous and flexible array members
#define _DEFAULT_SOURCE
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <ucontext.h>
#include <unistd.h>

int main(void) {
    printf("%zu %zu %zu\n", sizeof(siginfo_t), sizeof(ucontext_t), sizeof(struct cmsghdr));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(8080);
    addr.sin_addr.s_addr = inet_addr("127.0.0.1");
    printf("%d %d %s\n", addr.sin_family, ntohs(addr.sin_port), inet_ntoa(addr.sin_addr));

    int fds[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0) return 1;
    char buf[3];
    memset(buf, 0, sizeof(buf));
    int sent = write(fds[0], "hi", 2);
    int received = read(fds[1], buf, 2);
    printf("%d %d %s\n", sent, received, buf);

    int pid = fork();
    if (pid == 0) _exit(7);
    int status = 0;
    waitpid(pid, &status, 0);
    printf("%d %d\n", WIFEXITED(status) ? 1 : 0, WEXITSTATUS(status));
    printf("%d %d %d\n", SIGINT, SIGTERM, kill(getpid(), 0));
    return 0;
}
