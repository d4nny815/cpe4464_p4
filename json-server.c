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

typedef struct req_t {
    // ! dont need method since only GET is supported
    char* path;
    char* version;
} req_t;

req_t* req_init(void);
void req_free(req_t* req);

int read_req(int fd, req_buf_t* req);
char* dup_str(const char* src);
int parse_req(req_buf_t* buf, req_t* req);
char* gen_resp(req_t* req, bool* do_quit);
int send_resp(int fd, char* response_msg);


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

        // alloc req buf
        req_buf_t* req_buf = req_buf_init(REQ_BUF_INIT_CAP);
        if (!req_buf) {
            fprintf(stderr, "Failed to initialize request buffer\n");
            close(client_fd);
            break;
        }

        // read request
        if (read_req(client_fd, req_buf) < 0) {
            fprintf(stderr, "Failed to read request\n");
            req_buf_free(req_buf);
            close(client_fd);
            break;
        }

        // parse req
        req_t* req = req_init();
        if (!req || parse_req(req_buf, req) < 0) {
            fprintf(stderr, "Invalid request. Try again\n");
            req_buf_free(req_buf);
            req_free(req);
            close(client_fd);
            break;
        }
        req_buf_free(req_buf);

        // gen resp
        bool do_quit = false;
        char* response_msg = gen_resp(req, &do_quit);
        req_free(req); // no longer needed
        if (!response_msg) {
            close(client_fd);
            break;
        }

        // send resp
        if (send_resp(client_fd, response_msg) < 0) {
            free(response_msg);
            close(client_fd);
            break;
        }
        free(response_msg);

        // close client conn
        close(client_fd);
        if (do_quit) {
            stop_running = 1;
        }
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


char* dup_str(const char* src) {
    /*
    malloc a copy so smartalloc can free it
    return the copy, or NULL if malloc fails
    */

    char* copy = malloc(strlen(src) + 1);
    if (!copy) {
        return NULL;
    }
    strcpy(copy, src);
    copy[strlen(src)] = '\0';
    return copy;
}

req_t* req_init(void) {
    req_t* req = malloc(sizeof(req_t));
    if (!req) {
        return NULL;
    }

    req->path = NULL;
    req->version = NULL;
    return req;
}

void req_free(req_t* req) {
    if (!req) {
        return;
    }
    free(req->path);
    free(req->version);
    free(req);
}

int parse_req(req_buf_t* buf, req_t* req) {
    /*
    parse request from req_buf_t into req
    return 0 if valid request
    return -1 if invalid request
    */

    // dup string so dont lose it
    char* buffer = dup_str((char*)buf->data);
    if (!buffer) {
        fprintf(stderr, "Failed to allocate buffer\n");
        return -1;
    }

    // read <METHOD>
    // if not GET, reject
    char* method = strtok(buffer, " ");
    if (!method || strcmp(method, "GET") != 0) {
        fprintf(stderr, "Method not supported\n");
        free(buffer);
        return -1;
    }

    // read <URL>
    char* url = strtok(NULL, " ");
    if (!url) {
        fprintf(stderr, "No URL found\n");
        free(buffer);
        return -1;
    }

    // read <VERSION>
    // both "HTTP/1.1" and "HTTP1.1" match
    char* version = strtok(NULL, " \r\n");
    if (!version ||
        (strcmp(version, "HTTP/1.1") != 0 && strcmp(version, "HTTP1.1") != 0)) {
        fprintf(stderr, "Version not supported\n");
        free(buffer);
        return -1;
    }

    // req now owns copies of url and version
    req->path = dup_str(url);
    req->version = dup_str(version);
    
    // clean up
    free(buffer);
    if (!req->path || !req->version) {
        return -1;
    }

    return 0;
}

char* gen_resp(req_t* req, bool* do_quit) {
    /*
    build a 200 JSON response for a good path
    return malloc'd message
    return NULL if the path is invalid
    set do_quit if the path is /json/quit
    */

    const char* body = NULL;
    *do_quit = false;

    // validate the path here
    // TODO: open file and read contents into body
    if (strcmp(req->path, "/json/implemented.json") == 0) {
        body = "[{\"feature\": \"about\", \"URL\": \"/json/about\"},{\"feature\": \"quit\", \"URL\": \"/json/quit\"}]";
    } else if (strcmp(req->path, "/json/about.json") == 0) {
        body = "{\"author\": \"Daniel Gutierrez\", \"email\": \"jguti151@calpoly.edu\", \"major\": \"CPE\"}";
    } else if (strcmp(req->path, "/json/quit.json") == 0) {
        body = "{\"result\": \"success\"}";
        *do_quit = true;
    } else {
        fprintf(stderr, "Unknown path: %s\n", req->path);
        return NULL;
    }

    char* response_code = "HTTP/1.1 200 OK\r\n";
    char* response_type = "Content-Type: application/json\r\n";
    char content_length[64];
    sprintf(content_length, "Content-Length: %zu\r\n\r\n", strlen(body));

    size_t response_len = strlen(response_code) + strlen(response_type) + strlen(content_length) + strlen(body);
    char* response_msg = malloc(response_len + 1);
    if (!response_msg) {
        fprintf(stderr, "Failed to allocate response\n");
        return NULL;
    }

    // ? should there be a null terminator here?
    sprintf(response_msg, "%s%s%s%s", response_code, response_type, content_length, body);
    
    return response_msg;
}

int send_resp(int fd, char* response_msg) {
    /*
    write the whole response
    return 0 if all bytes were written
    return -1 on error
    */

    size_t sent = 0;
    size_t response_len = strlen(response_msg);
    while (sent < response_len) {
        ssize_t nwrite = write(fd, response_msg + sent, response_len - sent);
        if (nwrite < 0) {
            return -1;
        }
        if (nwrite == 0) {
            return -1;
        }
        sent += (size_t)nwrite;
    }
    return 0;
}

