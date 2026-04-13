#include <cstring>
#include <iostream>
using namespace std;
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <vector>
#include "hashtable.h"

enum {
    TAG_NIL = 0,    // nil
    TAG_ERR = 1,    // error code + msg
    TAG_STR = 2,    // string
    TAG_INT = 3,    // int64
    TAG_DBL = 4,    // double
    TAG_ARR = 5,    // array
};

struct Entry {
    HNode node;
    std::string key;
    std::string val;
};

// The global database state
static struct {
    HMap db;
} g_data;

// It solves the problem of 2 same hashes in hashtable for diff objects by
// comparing the value with the actual value associated with the hash.
static bool entry_eq(HNode *lhs, HNode *rhs) {
    struct Entry *le = container_of(lhs, struct Entry, node);
    struct Entry *re = container_of(rhs, struct Entry, node);
    return le->key == re->key;
}

// FNV-1a hash algorithm
static uint64_t str_hash(const uint8_t *data, size_t len) {
    uint32_t h = 0x811C9DC5;
    for (size_t i = 0; i < len; i++) {
        h = (h ^ data[i]) * 0x01000193;
    }
    return h;
}

// this buffer is used in Conn object to store incoming and outgoing data for efficient buffer handling
struct Buffer {
    uint8_t *buffer_begin;
    uint8_t *buffer_end;
    uint8_t *data_begin;
    uint8_t *data_end;
};

// each socket from where we will receive a connection, we'll make a Conn object of it. it will contain fd, want_read, want_write
// and want_close. want_read true & want_write false means we are listening for new data and will store it in incoming buffer and
// want_read false & want_Write true means we are writing new data in outgoing which needs to be sent over the socket.
// if there is any error during the process then want_close will be set to true so the connection can be closed.
struct Conn {
    int fd = -1;
    bool want_read = false;
    bool want_write = false;
    bool want_close = false;
    Buffer incoming;
    Buffer outgoing;
};

// this non blocks the socket that means if we didnt receive anything from the socket then give an error instead of waiting
static void fd_set_nb(int fd) {
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
}

// here first we see if we have enough space to add our data at the back of the buffer. if we dont then
// we see that if we can make space after adjusting location of current data. if we cant then
// we allocate new memory and shift old data there and then append new data after old data.
static void buf_append(Buffer *buf, const uint8_t *data, size_t len) {
    size_t size = buf->data_end - buf->data_begin;
    size_t capacity = buf->buffer_end - buf->buffer_begin;

    if (buf->buffer_end - buf->data_end < len) {
        if (capacity - size < len) {
            size_t new_capacity = max(capacity * 2, size + len);
            if (!new_capacity) {
                abort();
            }

            size_t offset_begin = buf->data_begin - buf->buffer_begin;
            size_t offset_end = buf->data_end - buf->buffer_begin;
            buf->buffer_begin = (uint8_t *)realloc(buf->buffer_begin, new_capacity);
            buf->buffer_end = buf->buffer_begin + new_capacity;
            buf->data_begin = buf->buffer_begin + offset_begin;
            buf->data_end = buf->buffer_begin + offset_end;

        } else {
            memmove(buf->buffer_begin, buf->data_begin, size);
            buf->data_begin = buf->buffer_begin;
            buf->data_end = buf->buffer_begin + size;
        }
    }

    memcpy(buf->data_end, data, len);
    buf->data_end += len;
}

// here we "delete" data by just moving the pointer forward.
static void buf_consume(Buffer *buf, size_t n) {
    buf->data_begin += n;
}

// this method checks how many strings we received and then sets the number in &out and
// advance the cur pointer by 4
static bool read_u32(const uint8_t *&cur, const uint8_t *end, uint32_t &out) {
    if (cur + 4 > end) {
        return false;
    }
    memcpy(&out, cur, 4);
    cur += 4;
    return true;
}

// This method reads the string from the pointer, store it in the array and
// advance the pointer by the length of the string
static bool read_str(const uint8_t *&cur, const uint8_t *end, size_t n, string &out) {
    if (cur + n > end) {
        return false;
    }
    out.assign(cur, cur + n);
    cur += n;
    return true;
}

// this method parses our request by looping of the vector until all the strings have been read
static int32_t parse_req(const uint8_t *data, size_t size, vector<std::string> &out) {
    const uint8_t *end = data + size;
    uint32_t nstr = 0;

    if (!read_u32(data, end, nstr)) {
        return -1;
    }

    while (out.size() < nstr) {
        uint32_t len = 0;
        if (!read_u32(data, end, len)) {
            return -1;
        }
        out.push_back(string());
        if (!read_str(data, end, len, out.back())) {
            return -1;
        }
    }

    if (data != end) {
        return -1;
    }
    return 0;
}

static void out_nil(Buffer &out) {
    uint8_t tag = TAG_NIL;
    buf_append(&out, &tag, 1);
}

static void out_str(Buffer &out, const char *s, size_t size) {
    uint8_t tag = TAG_STR;
    uint32_t len = size;
    buf_append(&out, &tag, 1);
    buf_append(&out, (const uint8_t *)&len, 4);
    buf_append(&out, (const uint8_t *)s, size);
}


static void out_int(Buffer &out, int64_t val) {
    uint8_t tag = TAG_INT;
    buf_append(&out, &tag, 1);
    buf_append(&out, (const uint8_t *)&val, 8);
}

static void out_arr(Buffer &out, uint32_t n) {
    uint8_t tag = TAG_ARR;
    buf_append(&out, &tag, 1);
    buf_append(&out, (const uint8_t *)&n, 4);
}

static void response_begin(Buffer &out, size_t *header) {
    *header = out.data_end - out.data_begin;
    size_t data = 0;
    buf_append(&out, (const uint8_t *)&data, 4);
}

static void response_end(Buffer &out, size_t header) {
    const size_t len = out.data_end - out.data_begin - header - 4;
    const uint32_t len_u32 = len;
    memcpy(out.data_begin + header, &len_u32, 4);
}

// this implements the query in the request. it implements get, set & del queries.
// It first appends the length of the data, then the status code then the data, if needed.
static void do_request(vector<std::string> &cmd, Buffer &out) {

    if (cmd.size() == 2 && cmd[0] == "get") {

        Entry temp;
        temp.key = cmd[1];
        temp.node.hcode = str_hash((uint8_t *)temp.key.data(), temp.key.size());
        HNode *ptr = hm_lookup(&g_data.db, &temp.node, &entry_eq);
        if (ptr == nullptr) {
            out_nil(out);
        } else {
            string val = container_of(ptr, Entry, node)->val;
            out_str(out, val.data(), val.size());
        }
    } else if (cmd.size() == 3 && cmd[0] == "set") {
        Entry temp;
        temp.key = cmd[1];
        temp.node.hcode = str_hash((uint8_t *)temp.key.data(), temp.key.size());
        HNode *ptr = hm_lookup(&g_data.db, &temp.node, &entry_eq);
        if (ptr == nullptr) {
            auto *new_entry = new Entry();
            new_entry->key = cmd[1];
            new_entry->val = cmd[2];
            new_entry->node.hcode = str_hash((uint8_t *)new_entry->key.data(), new_entry->key.size());
            hm_insert(&g_data.db, &new_entry->node);
        } else {
            container_of(ptr, Entry, node)->val = cmd[2];
        }
        out_nil(out);
    } else if (cmd.size() == 2 && cmd[0] == "del") {
        Entry temp;
        temp.key = cmd[1];
        temp.node.hcode = str_hash((uint8_t *)temp.key.data(), temp.key.size());
        HNode *ptr = hm_delete(&g_data.db, &temp.node, &entry_eq);
        if (ptr == nullptr) {
            out_int(out, 0);
        } else {
            delete container_of(ptr, Entry, node);
            out_int(out, 1);
        }
    } else {
        out_nil(out);
    }
}

// first check if we received complete length of our msg, then check that if we receive our complete msg then
// copy the msg in conn->outgoing and clear the incoming buffer
static bool try_one_request(Conn *conn) {

    size_t size = conn->incoming.data_end - conn->incoming.data_begin;
    if (size < 4) {
        return false;
    }

    uint32_t len = 0;
    memcpy(&len, conn->incoming.data_begin, 4);

    if (size < len + 4) {
        return false;
    }

    const uint8_t *request = conn->incoming.data_begin + 4;

    vector<std::string> cmd;
    if (parse_req(request, len, cmd) < 0) {
        conn->want_close = true;
        return false;
    }
    size_t header_position = 0;
    response_begin(conn->outgoing, &header_position);
    do_request(cmd, conn->outgoing);
    response_end(conn->outgoing, header_position);
    buf_consume(&conn->incoming, 4 + len);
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
    conn->incoming = {nullptr, nullptr, nullptr, nullptr};
    conn->outgoing = {nullptr, nullptr, nullptr, nullptr};
    return conn;
}

// write to the socket and then empty the outgoing buffer
static void handle_write(Conn *conn) {
    uint8_t buf[64 * 1024];
    size_t n = conn->outgoing.data_end - conn->outgoing.data_begin;
    memcpy(buf, conn->outgoing.data_begin, n);
    ssize_t rv = write(conn->fd, buf, n);

    // we're calling this in handle_read as well so have to include this if block. if cant find data then we return
    // to event loop and try again
    if (rv < 0 && errno == EAGAIN) {
        return;
    }

    if (rv < 0) {
        conn->want_close = true;
        return;
    }

    buf_consume(&conn->outgoing, (size_t)rv);

    if (conn->outgoing.data_end - conn->outgoing.data_begin == 0) {
        conn->want_write = false;
        conn->want_read = true;
    }
}

// read the socket and store the data in incoming buffer and then pass the conn in try_one_request
static void handle_read(Conn *conn) {
    uint8_t buf[64 * 1024];
    ssize_t rv = read(conn->fd, buf, sizeof(buf));

    if (rv <= 0) {
        conn->want_close = true;
        return;
    }

    buf_append(&conn->incoming, buf, (size_t)rv);
    // this is done so we can empty the incoming buffer completely
    while (try_one_request(conn)) {}

    if (conn->outgoing.data_end - conn->outgoing.data_begin > 0) {
        conn->want_write = true;
        conn->want_read = false;
    }

    return handle_write(conn);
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
                // deallocate memory from the buffers
                free(conn->incoming.buffer_begin);
                free(conn->outgoing.buffer_begin);
                delete conn;
            }
        }
    }
    return 0;
}

