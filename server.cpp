#include <cstring>
#include <iostream>
using namespace std;
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <vector>

// each socket from where we will receive a connection, we'll make a Conn object of it. it will contain fd, want_read, want_write
// and want_close. want_read true & want_write false means we are listening for new data and will store it in incoming buffer and
// want_read false & want_Write true means we are writing new data in outgoing which needs to be sent over the socket.
// if there is any error during the process then want_close will be set to true so the connection can be closed.
struct Conn {
    int fd = -1;
    bool want_read = false;
    bool want_write = false;
    bool want_close = false;
    std::vector<uint8_t> incoming;
    std::vector<uint8_t> outgoing;
};

// this non blocks the socket that means if we didnt receive anything from the socket then give an error instead of waiting
static void fd_set_nb(int fd) {
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
}

static void buf_append(std::vector<uint8_t> &buf, const uint8_t *data, size_t len) {
    buf.insert(buf.end(), data, data + len);
}

static void buf_consume(std::vector<uint8_t> &buf, size_t n) {
    buf.erase(buf.begin(), buf.begin() + n);
}

// first check if we received complete length of our msg, then check that if we receive our complete msg then
// copy the msg in conn->outgoing and clear the incoming buffer
static bool try_one_request(Conn *conn) {
    if (conn->incoming.size() < 4) {
        return false;
    }

    uint32_t len = 0;
    memcpy(&len, conn->incoming.data(), 4);

    if (conn->incoming.size() < len + 4) {
        return false;
    }

    const uint8_t *request = &conn->incoming[4];

    printf("Client says: %.*s\n", len, request);
    buf_append(conn->outgoing, (const uint8_t *)&len, 4);
    buf_append(conn->outgoing, request, len);
    buf_consume(conn->incoming, 4 + len);
    return true;
}

// accept a connection fd, set it to non blocking & return a Conn object
static Conn *handle_accept(int fd) {
    struct sockaddr_in client_addr = {};
    socklen_t addrlen = sizeof(client_addr);
    int connfd = accept(fd, (struct sockaddr *)&client_addr, &addrlen);
    if (connfd < 0) {
        return NULL;
    }
    fd_set_nb(connfd);

    Conn* conn = new Conn();
    conn->fd = connfd;
    conn->want_read = true;
    return conn;
}

// read the socket and store the data in incoming buffer and then pass the conn in try_one_request
static void handle_read(Conn *conn) {
    uint8_t buf[64 * 1024];
    ssize_t rv = read(conn->fd, buf, sizeof(buf));

    if (rv <= 0) {
        conn->want_close = true;
        return;
    }

    buf_append(conn->incoming, buf, (size_t)rv);
    try_one_request(conn);

    if (conn->outgoing.size() > 0) {
        conn->want_write = true;
        conn->want_read = false;
    }
}

// write to the socket and then empty the outgoing buffer
static void handle_write(Conn *conn) {
    uint8_t buf[64 * 1024];
    size_t n = conn->outgoing.size();
    memcpy(buf, conn->outgoing.data(), n);
    ssize_t rv = write(conn->fd, buf, n);

    if (rv < 0) {
        conn->want_close = true;
        return;
    }

    buf_consume(conn->outgoing, (size_t)rv);

    if (conn->outgoing.size() == 0) {
        conn->want_write = false;
        conn->want_read = true;
    }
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

    // this is array where we're keeping track of all client connections by storing them on the index which is same as their fd.
    vector<Conn *> fd2conn;

    // list of fds on which we have to watch for the corresponding event emitted so we can handle read or write according to
    // the reevent we receive of the corresponding fd.
    vector<struct pollfd> poll_args;

    while (true) {

        poll_args.clear();

        // add the listening socket at index 0 which listens for events from client
        struct pollfd pollfd = {fd, POLLIN, 0};
        poll_args.push_back(pollfd);

        // add the accepted connections in poll_args so that their events can be listened to.
        for (Conn *conn : fd2conn) {
            if (!conn) {
                continue;
            }

            struct pollfd pfd = {conn->fd, POLLERR, 0};
            if (conn->want_read) {
                pfd.events |= POLLIN;
            }
            if (conn->want_write) {
                pfd.events |= POLLOUT;
            }
            poll_args.push_back(pfd);
        }

        // poll the fds so that we can handle the one which produce a reevent
        int ev = poll(poll_args.data(), poll_args.size(), -1);

        if (ev < 0 && errno == EINTR) {
            continue;
        }

        if (ev < 0) {
            return -1;
        }

        // if received an event from a new client then add it to fd2conn list so that
        // we can listen to their events in the next iteration of the while loop
        if (poll_args[0].revents) {
            Conn* conn = handle_accept(fd);

            if (conn) {
                if (conn->fd >= fd2conn.size()) {
                    fd2conn.resize(conn->fd+1);
                }
                fd2conn[conn->fd] = conn;
            }
        }

        // iterate on the polled fds and see if we received any reevent if yes then act accordingly
        for (int i=1;i<poll_args.size();i++) {
            uint32_t updated_reevents = poll_args[i].revents;
            Conn *conn = fd2conn[poll_args[i].fd];
            if (updated_reevents & POLLIN) {
                handle_read(conn);
            }
            if (updated_reevents & POLLOUT) {
                handle_write(conn);
            }

            if (updated_reevents & POLLERR || conn->want_close) {
                close(conn->fd);
                fd2conn[conn->fd] = NULL;
                delete conn;
            }
        }
    }
    return 0;
}

