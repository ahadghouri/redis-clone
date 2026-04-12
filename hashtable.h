#pragma once
#include <cstddef>
#include <cstdint>

// HNode is the tracking tag of Entry. This get mem address of Entry,
// gets offset of node and subtract it to get the Entry object associated with that HNode.
#define container_of(ptr, type, member) ({                  \
const typeof( ((type *)0)->member ) *__mptr = (ptr);    \
(type *)( (char *)__mptr - offsetof(type, member) ); })

// Using intrusive data structure here, so this node is a hook that will be placed inside the
// data. It contains the pointer to the next item in the list and a 64-bit hashcode, which is stored so that
// we don't have to use the hash function more than once.
struct HNode {
    HNode *next = nullptr;
    uint64_t hcode = 0;
};

// This is data node containing pointer to the array of hashtable buckets. Its size must always be 2^n,
// mask which is always table size - 1 so that we can perform bitwise & for lookup of the right bucket and
// size which keeps track of the number of keys in the table so we know when to resize the table.
struct HTable {
    HNode **table = nullptr;
    size_t mask = 0;
    size_t size = 0;
};

struct HMap {
    HTable newer;
    HTable older;
    size_t migrate_pos = 0;
};

HNode *hm_lookup(HMap *hmap, HNode *key, bool (*eq)(HNode *, HNode *));
void hm_insert(HMap *hmap, HNode *node);
HNode *hm_delete(HMap *hmap, HNode *key, bool (*eq)(HNode *, HNode *));