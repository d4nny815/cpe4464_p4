#include "smartalloc.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <stdbool.h>
#include <signal.h>

static volatile sig_atomic_t stop_running = 0;

static void handle_sigint(int _) {
    stop_running = 1;
}

int main(int argc, char *argv[]) {
    // take in arg
    int sockfd;
    int port;
    bool is_v6 = false;
    struct sockaddr_in addr;
    struct sockaddr_in6 addr6;
    socklen_t addrlen;
    struct sigaction sig_act;

    memset(&addr, 0, sizeof(addr));
    memset(&addr6, 0, sizeof(addr6));
    memset(&sig_act, 0, sizeof(sig_act));

    if (argc >= 2) {
        // check if it's v4 or v6
        if (inet_pton(AF_INET6, argv[1], &addr6.sin6_addr) == 1) {
            is_v6 = true;
        } else if (inet_pton(AF_INET, argv[1], &addr.sin_addr) == 1) {
            is_v6 = false;
        } else {
            fprintf(stderr, "Invalid address: %s\n", argv[1]);
            return 1;
        }

        if (is_v6) {
            // bind on v6
            sockfd = socket(AF_INET6, SOCK_STREAM, 0);
            if (sockfd < 0) {
                perror("socket");
                return 1;
            }
            
            int v6only = 1;
            if (setsockopt(sockfd, IPPROTO_IPV6, IPV6_V6ONLY, &v6only, sizeof(v6only)) < 0) {
                perror("setsockopt");
                return 1;
            }

            addr6.sin6_family = AF_INET6;
            addr6.sin6_port = htons(0);
            if (bind(sockfd, (struct sockaddr *)&addr6, sizeof(addr6)) < 0) {
                perror("bind");
                return 1;
            }
        } else {
            // bind on v4
            sockfd = socket(AF_INET, SOCK_STREAM, 0);
            if (sockfd < 0) {
                perror("socket");
                return 1;
            }

            addr.sin_family = AF_INET;
            addr.sin_port = htons(0);
            if (bind(sockfd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
                perror("bind");
                return 1;
            }
        }
    } else {
        // bind on v6
        sockfd = socket(AF_INET6, SOCK_STREAM, 0);
        if (sockfd < 0) {
            perror("socket");
            return 1;
        }

        // allow ipv4
        int v6only = 0;
        if (setsockopt(sockfd, IPPROTO_IPV6, IPV6_V6ONLY, &v6only, sizeof(v6only)) != 0) {
            perror("setsockopt");
            return 1;
        }
        // bind to any addr
        addr6.sin6_family = AF_INET6;
        addr6.sin6_addr = in6addr_any; // FIXME: use this to submit
        addr6.sin6_port = htons(0);
        // addr6.sin6_addr = in6addr_loopback;
        if (bind(sockfd, (struct sockaddr *)&addr6, sizeof(addr6)) != 0) {
            perror("bind");
            return 1;
        }
    }

    // set up socket (v4 and v6)
    if (listen(sockfd, SOMAXCONN) < 0) {
        perror("listen");
        return 1;
    }

    // print BANNER
    // get port
    if (argc == 2 && !is_v6) {
        addrlen = sizeof(addr);
        if (getsockname(sockfd, (struct sockaddr *)&addr, &addrlen) != 0) {
            perror("getsockname");
            return 1;
        }
        port = ntohs(addr.sin_port);
    } else {
        addrlen = sizeof(addr6);
        if (getsockname(sockfd, (struct sockaddr *)&addr6, &addrlen) != 0) {
            perror("getsockname");
            return 1;
        }
        port = ntohs(addr6.sin6_port);
    }
    fprintf(stdout, "HTTP server is using TCP port %d\nHTTPS server is using TCP port -1\n", port);
    fflush(stdout);

    // main logic
    // TODO:
    sig_act.sa_handler = handle_sigint;
    sigemptyset(&sig_act.sa_mask);
    if (sigaction(SIGINT, &sig_act, NULL) != 0) {
        perror("sigaction");
        close(sockfd);
        return 1;
    }

    while (!stop_running) {
        pause();
    }

    // clean up
    fprintf(stdout, "Server exiting cleanly.\n");
    fflush(stdout);
    close(sockfd);

    return 0;
}



