#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include "hashtable.h"

static void h_init(HTable *htable, size_t n) {
    assert(n > 0 && ((n - 1) & n) == 0);
    // n must be a power of 2
    htable->table = (HNode **)calloc(n, sizeof(HNode *));
    htable->mask = n - 1;
    htable->size = 0;
}

static void h_insert(HTable *htable, HNode *node) {
    size_t bkt_idx = node->hcode & htable->mask;
    node->next = htable->table[bkt_idx];
    htable->table[bkt_idx] = node;
    htable->size++;
}

static HNode **h_lookup(HTable *htable, HNode *key, bool (*eq)(HNode *, HNode *)) {
    size_t bkt_idx = key->hcode & htable->mask;
    HNode **ptr = &htable->table[bkt_idx];
    while (*ptr != nullptr) {
        if ((*ptr)->hcode == key->hcode && eq(*ptr, key)) {
            return ptr;
        }
        ptr = &(*ptr)->next;
    }
    return nullptr;
}

static HNode *h_detach(HTable *htable, HNode **from) {
    HNode *node = *from;
    *from = node->next;
    htable->size--;
    return node;
}

void hm_help_rehashing(HMap *hmap) {

    if (hmap->older.table == nullptr) {
        return;
    }
    int count = 0;
    while (count < 128 && hmap->older.size > 0) {
        HNode **ptr = &hmap->older.table[hmap->migrate_pos];

        if (*ptr == nullptr) {
            hmap->migrate_pos++;
            continue;
        }

        HNode *node = h_detach(&hmap->older, ptr);
        h_insert(&hmap->newer, node);
        count++;
    }

    if (hmap->older.size == 0) {
        free(hmap->older.table);
        hmap->older = {};
        hmap->migrate_pos = 0;
    }
}

void hm_trigger_rehashing(HMap *hmap) {
    hmap->older = hmap->newer;
    h_init(&hmap->newer, (hmap->newer.mask + 1) * 2);
    hmap->migrate_pos = 0;
}

HNode *hm_lookup(HMap *hmap, HNode *key, bool (*eq)(HNode *, HNode *)) {
    hm_help_rehashing(hmap);
    HNode **ptr = h_lookup(&hmap->newer, key, eq);
    if (!ptr) {
        ptr = h_lookup(&hmap->older, key, eq);
    }
    return ptr ? *ptr : nullptr;
}

HNode *hm_delete(HMap *hmap, HNode *key, bool (*eq)(HNode *, HNode *)) {
    hm_help_rehashing(hmap);
    HNode **ptr = h_lookup(&hmap->newer, key, eq);
    if (ptr) {
        return h_detach(&hmap->newer, ptr);
    }
    ptr = h_lookup(&hmap->older, key, eq);
    if (ptr) {
        return h_detach(&hmap->older, ptr);
    }
    return nullptr;
}

void hm_insert(HMap *hmap, HNode *node) {
    if (!hmap->newer.table) {
        h_init(&hmap->newer, 4);
    }
    h_insert(&hmap->newer, node);

    if (!hmap->older.table) {
        size_t threshold = (hmap->newer.mask + 1) * 8;
        if (hmap->newer.size >= threshold) {
            hm_trigger_rehashing(hmap);
        }
    }
    hm_help_rehashing(hmap);
}
