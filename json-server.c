#include "smartalloc.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <stdbool.h>
#include <signal.h>
#include <errno.h>
#include <poll.h>
#include <stdint.h>

#define REQ_BUF_INIT_CAP 1024

static volatile sig_atomic_t stop_running = 0;

static void handle_sigint(int unused) {
    (void)unused;
    stop_running = 1;
}


typedef struct req_buf_t {
    uint8_t* data;
    size_t len;
    size_t cap;
} req_buf_t;

req_buf_t* req_buf_init(size_t cap);
void req_buf_free(req_buf_t* req);
bool resize_req_buf(req_buf_t* req, size_t new_cap);

int read_req(int fd, req_buf_t* req);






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
        // bind on both v4 and v6
        is_v6 = true;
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
        addr6.sin6_addr = in6addr_any;
        addr6.sin6_port = htons(0);
        if (bind(sockfd, (struct sockaddr *)&addr6, sizeof(addr6)) != 0) {
            perror("bind");
            return 1;
        }
    }

    // set up socket (v4 and v6)
    if (listen(sockfd, SOMAXCONN) < 0) {
        perror("listen");
        close(sockfd);
        return 1;
    }

    // print BANNER
    // get port
    if (!is_v6) {
        addrlen = sizeof(addr);
        if (getsockname(sockfd, (struct sockaddr *)&addr, &addrlen) != 0) {
            perror("getsockname");
            close(sockfd);
            return 1;
        }
        port = ntohs(addr.sin_port);
    } else {
        addrlen = sizeof(addr6);
        if (getsockname(sockfd, (struct sockaddr *)&addr6, &addrlen) != 0) {
            perror("getsockname");
            close(sockfd);
            return 1;
        }
        port = ntohs(addr6.sin6_port);
    }
    fprintf(stdout, "HTTP server is using TCP port %d\nHTTPS server is using TCP port -1\n", port);
    fflush(stdout);

    // set up signal handlers
    sig_act.sa_handler = handle_sigint;
    sigemptyset(&sig_act.sa_mask);
    if (sigaction(SIGINT, &sig_act, NULL) != 0) {
        perror("sigaction");
        close(sockfd);
        return 1;
    }

    // main loop
    while (!stop_running) {
        // accept client conn
        int client_fd = accept(sockfd, NULL, NULL);
        if (client_fd < 0) {
            perror("accept");
            break;
        }

        // read request
        req_buf_t* req = req_buf_init(REQ_BUF_INIT_CAP);
        if (!req) {
            fprintf(stderr, "Failed to initialize request buffer\n");
            close(client_fd);
            break;
        }

        if (read_req(client_fd, req) < 0) {
            fprintf(stderr, "Failed to read request\n");
            req_buf_free(req);
            close(client_fd);
            break;
        }

        // parse
        //   read <METHOD>
        //     if not GET, reject
        //   read <URL>
        //     build file path
        //     ? should I validate the path here?
        //   read <VERSION>
        //     if not HTTP/1.1, reject
        // ? should I strdup before strtok? maybe once I malloc
        // char* method = strtok(buffer, " ");
        // if (strcmp(method, "GET") != 0) {
        //     printf("Method not supported: %s\n", method);
        //     // TODO: reject
        // }

        // char* url = strtok(NULL, " ");
        // if (!url) {
        //     printf("No URL found\n");
        //     // TODO: reject
        // }

        // char* version = strtok(NULL, " ");
        // if (strcmp(version, "HTTP/1.1\r\n\r\n") != 0 ||
        //     strcmp(version, "HTTP1.1\r\n\r\n") != 0) {
        //     printf("Version not supported: %s\n", version);
        //     // TODO: reject
        // }

        // printf("Method: %s\n", method);
        // printf("URL: %s\n", url);
        // printf("Version: %s\n", version);

        // gen resp
        // TODO: what are the response codes?
        // 200: OK

        char* response_code = "HTTP/1.1 200 OK\r\n";
        char* response_headers = "Content-Type: text/html\r\nContent-Length: 12\r\n\r\n";
        char* response_body = "Hello, World!";
        // pieces + the extra "\r\n\r\n" in the format + the NUL
        size_t response_len = strlen(response_code) + strlen(response_headers) + strlen(response_body) + 4;
        char* response_msg = malloc(response_len + 1);
        if (!response_msg) {
            fprintf(stderr, "Failed to allocate response\n");
            req_buf_free(req);
            close(client_fd);
            break;
        }
        sprintf(response_msg, "%s%s%s\r\n\r\n", response_code, response_headers, response_body);

        // send resp
        write(client_fd, response_msg, strlen(response_msg));
        free(response_msg);
        req_buf_free(req);

        // close client conn
        close(client_fd);
        break;
    }

    // clean up
    fprintf(stdout, "Server exiting cleanly.\n");
    fflush(stdout);
    close(sockfd);

    return 0;
}


req_buf_t* req_buf_init(size_t cap) {
    req_buf_t* req = malloc(sizeof(req_buf_t));
    if (!req) {
        return NULL;
    }

    req->data = malloc(cap);
    if (!req->data) {
        free(req);
        return NULL;
    }

    req->len = 0;
    req->cap = cap;
    
    return req;
}

void req_buf_free(req_buf_t* req) {
    if (!req) {
        return;
    }
    free(req->data);
    free(req);
}

bool resize_req_buf(req_buf_t* req, size_t new_cap) {
    uint8_t* new_data = realloc(req->data, new_cap);
    if (!new_data) {
        return false;
    }

    req->data = new_data;
    req->cap = new_cap;
    return true;
}

int read_req(int fd, req_buf_t* req) {
    /*
    read request from fd into req_buf_t, blocks until request is complete
    return 0 if \r\n\r\n found
    return -1 if EOF or error
    */

    while (!stop_running) {
        // set up pollfd
        struct pollfd pollfd = {
            fd,
            POLLIN,
            0,
        };

        if (poll(&pollfd, 1, -1) < 0) {
            perror("poll");
            return -1;
        }
        
        if (!(pollfd.revents & POLLIN)) { // no data available
            return -1;
        }

        // read into tmp buf
        char tmp_buf[1024];
        ssize_t bytes_read = read(fd, tmp_buf, sizeof(tmp_buf));
        if (bytes_read < 0) {
            perror("read");
            return -1;
        }

        if (bytes_read == 0) {
            return -1;
        }

        // keep growing chunk if needed
        while (req->len + (size_t)bytes_read + 1 > req->cap) {
            if (req->cap > SIZE_MAX / 2 || !resize_req_buf(req, req->cap * 2)) {
                return -1;
            }
        }

        // append to buf
        memcpy(req->data + req->len, tmp_buf, (size_t)bytes_read);
        req->len += (size_t)bytes_read;
        req->data[req->len] = '\0';

        // check if "\r\n\r\n" found
        if (strstr((char *)req->data, "\r\n\r\n") != NULL) {
            return 0;
        }
    }

    return -1;
}


