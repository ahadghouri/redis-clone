#include <cstring>
#include <iostream>
using namespace std;
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>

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

static int32_t query(int fd, const char *text) {
    uint32_t len = (uint32_t)strlen(text);
    char wbuf[4100];
    memcpy(wbuf, &len, 4);
    memcpy(wbuf+4, text, len);
    int32_t rv = write_all(fd, wbuf, len+4);
    if (rv) {
        return rv;
    }

    char rbuf[4100];
    int32_t n = read_full(fd, rbuf, 4);
    if (n) {
        return n;
    }
    memcpy(&len, rbuf, 4);

    n = read_full(fd, &rbuf[4], len);
    if (n) {
        return n;
    }
    printf("server says: %.*s\n", len, &rbuf[4]);

    return 0;
}

int main() {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd<0) {
        cout << "Socket creation error" << endl;
    }

    struct sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = ntohs(1234);
    addr.sin_addr.s_addr = ntohl(INADDR_LOOPBACK);
    int rv = connect(fd, (struct sockaddr *)&addr, sizeof(addr));

    if (rv<0) {
        cout << "Connection error" << endl;
    }

    query(fd, "msg 1");
    query(fd, "msg 2");
    query(fd, "msg 3");

    close(fd);
}