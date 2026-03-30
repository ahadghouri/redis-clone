#include <cstring>
#include <iostream>
using namespace std;
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <vector>

static void fd_set_nonblock(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    flags |= O_NONBLOCK;
    fcntl(fd, F_SETFL, flags);
}

static int32_t read_full(int fd, char *buf, size_t n) {
    while ( n>0) {
        ssize_t rv = read(fd, buf, n);
        if (rv <= 0) {
            return -1;
        }
        n -= rv;
        buf += rv;
    }
    return 0;
}

static int32_t write_all(int fd, const char *buf, size_t n) {
    while ( n>0) {
        ssize_t rv = write(fd, buf, n);
        if (rv <= 0) {
            return -1;
        }
        n -= rv;
        buf += rv;
    }
    return 0;
}

static int32_t one_request(int connfd) {
    char rbuf[4100];
    ssize_t n = read_full(connfd, rbuf, 4);
    if (n < 0) {
        return -1;
    }
    uint32_t len = 0;
    memcpy(&len, rbuf, sizeof(uint32_t));

    n = read_full(connfd, rbuf, len);
    printf("client says: %.*s\n", len, rbuf);

    char reply[] = "world";
    char wbuf[4 + sizeof(reply)];
    len = (uint32_t)strlen(reply);
    memcpy(wbuf, &len, 4);
    memcpy(&wbuf[4], reply, len);
    return write_all(connfd, wbuf, 4+len);
}

int main() {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    int val = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &val, sizeof(val));

    struct sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(1234);
    addr.sin_addr.s_addr = htonl(0);

    int rv = bind(fd, (const struct sockaddr *)&addr, sizeof(addr));

    if (rv < 0) {
        cout << "bind failed" << endl;
    }

    rv = listen(fd, SOMAXCONN);
    if (rv < 0) {
        cout << "listen failed" << endl;
    }

    vector<struct pollfd> pollfds;
    struct pollfd pfd = { .fd = fd, .events = POLLIN };
    pollfds.push_back(pfd);
    fd_set_nonblock(fd);

    while (true) {
        int ev = poll(pollfds.data(), pollfds.size(), -1);
        if (ev <= 0) {
            return -1;
        }

        for (int i=0; i<pollfds.size(); i++) {
            if (pollfds[i].revents & POLLIN) {
                if (fd == pollfds[i].fd) {
                    struct sockaddr_in client_addr = {};
                    socklen_t client_len = sizeof(client_addr);
                    int connfd = accept(fd, (struct sockaddr *)&client_addr, &client_len);
                    if (connfd < 0) {
                        continue;
                    }
                    fd_set_nonblock(connfd);
                    pollfds.push_back({ .fd = connfd, .events = POLLIN });
                } else {
                    int32_t buf = one_request(pollfds[i].fd);
                    if (buf < 0) {
                        close(pollfds[i].fd);
                        pollfds.erase(pollfds.begin() + i);
                        i--;
                    }
                }
            }
        }
    }
    return 0;
}

