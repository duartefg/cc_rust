// Headers whose structs use anonymous and flexible array members, `packed` or `aligned`
#define _DEFAULT_SOURCE
#include <aio.h>
#include <arpa/inet.h>
#include <arpa/tftp.h>
#include <linux/types.h>
#include <net/ethernet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <ucontext.h>
#include <unistd.h>

int main(void) {
    printf("%zu %zu %zu\n", sizeof(siginfo_t), sizeof(ucontext_t), sizeof(struct cmsghdr));
    printf("%zu %zu %zu\n", sizeof(struct epoll_event), sizeof(struct ether_header), sizeof(struct tftphdr));
    printf("%zu %zu %zu\n", sizeof(struct aiocb), sizeof(pthread_mutex_t), sizeof(__s64));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(8080);
    addr.sin_addr.s_addr = inet_addr("127.0.0.1");
    printf("%d %d %s\n", addr.sin_family, ntohs(addr.sin_port), inet_ntoa(addr.sin_addr));

    int fds[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0) return 1;

    // An array of packed structs, filled in by the kernel
    int ep = epoll_create1(0);
    for (int i = 0; i < 2; i++) {
        struct epoll_event want;
        want.events = EPOLLOUT;
        want.data.u64 = 1000 + i;
        if (epoll_ctl(ep, EPOLL_CTL_ADD, fds[i], &want) != 0) return 1;
    }
    struct epoll_event ready[4];
    int n = epoll_wait(ep, ready, 4, 1000);
    long seen = 0;
    for (int i = 0; i < n; i++) seen += (long)ready[i].data.u64;
    printf("%d ready: %ld\n", n, seen);
    close(ep);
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
