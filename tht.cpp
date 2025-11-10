#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include <pthread.h>

typedef struct Node {
    uint8_t *key_ptr;   size_t key_len;
    uint8_t *val_ptr;   size_t val_len;
    struct Node *left;
    struct Node *right;
} Node;

typedef struct {
    Node *root;
    pthread_rwlock_t lock;
} Tree;


static int key_cmp(const uint8_t *a, size_t alen, const uint8_t *b, size_t blen) {
    size_t n = (alen < blen) ? alen : blen;
    if (n) {
        int r = memcmp(a, b, n);
        if (r) return (r < 0) ? -1 : +1;
    }
    if (alen == blen) return 0;
    return (alen < blen) ? -1 : +1;
}

static Node* node_new(const uint8_t *key_ptr, size_t key_len,
                      const uint8_t *val_ptr, size_t val_len)
{
    Node *nd = (Node*)malloc(sizeof(Node));
    if (!nd) return NULL;

    nd->left = nd->right = NULL;
    nd->key_ptr = NULL; nd->key_len = key_len;
    nd->val_ptr = NULL; nd->val_len = val_len;

    if (key_len) {
        nd->key_ptr = (uint8_t*)malloc(key_len);
        if (!nd->key_ptr) { free(nd); return NULL; }
        memcpy(nd->key_ptr, key_ptr, key_len);
    }
    if (val_len) {
        nd->val_ptr = (uint8_t*)malloc(val_len);
        if (!nd->val_ptr) { free(nd->key_ptr); free(nd); return NULL; }
        memcpy(nd->val_ptr, val_ptr, val_len);
    }
    return nd;
}

static void node_free(Node *n) {
    if (!n) return;
    free(n->key_ptr);
    free(n->val_ptr);
    free(n);
}

static void destroy_dfs(Node *n) {
    if (!n) return;
    destroy_dfs(n->left);
    destroy_dfs(n->right);
    node_free(n);
}

// 0 ok, -1 error
int tree_init(Tree *tree) {
    if (!tree) return -1;
    tree->root = NULL;
    if (pthread_rwlock_init(&tree->lock, NULL) != 0) return -1;
    return 0;
}

// frees everything; best-effort lock handling
void tree_destroy(Tree *tree) {
    if (!tree) return;
    if (pthread_rwlock_wrlock(&tree->lock) == 0) {
        destroy_dfs(tree->root);
        tree->root = NULL;
        pthread_rwlock_unlock(&tree->lock);
    } else {
        destroy_dfs(tree->root);
        tree->root = NULL;
    }
    pthread_rwlock_destroy(&tree->lock);
}

// 0 ok, -1 error
int tree_put(Tree *tree, const uint8_t *key_ptr, size_t key_len,
             const uint8_t *val_ptr, size_t val_len)
{
    if (!tree) return -1;
    if (!key_ptr && key_len > 0) return -1;

    if (pthread_rwlock_wrlock(&tree->lock) != 0) return -1;

    if (!tree->root) {
        Node *nd = node_new(key_ptr, key_len, val_ptr, val_len);
        if (!nd) { pthread_rwlock_unlock(&tree->lock); return -1; }
        tree->root = nd;
        pthread_rwlock_unlock(&tree->lock);
        return 0;
    }

    Node *cur = tree->root;
    for (;;) {
        int c = key_cmp(key_ptr, key_len, cur->key_ptr, cur->key_len);
        if (c == 0) {
            uint8_t *new_val = NULL;
            if (val_len) {
                new_val = (uint8_t*)malloc(val_len);
                if (!new_val) { pthread_rwlock_unlock(&tree->lock); return -1; }
                memcpy(new_val, val_ptr, val_len);
            }
            free(cur->val_ptr);
            cur->val_ptr = new_val;
            cur->val_len = val_len;
            pthread_rwlock_unlock(&tree->lock);
            return 0;
        } else if (c < 0) {
            if (!cur->left) {
                Node *nd = node_new(key_ptr, key_len, val_ptr, val_len);
                if (!nd) { pthread_rwlock_unlock(&tree->lock); return -1; }
                cur->left = nd;
                pthread_rwlock_unlock(&tree->lock);
                return 0;
            }
            cur = cur->left;
        } else {
            if (!cur->right) {
                Node *nd = node_new(key_ptr, key_len, val_ptr, val_len);
                if (!nd) { pthread_rwlock_unlock(&tree->lock); return -1; }
                cur->right = nd;
                pthread_rwlock_unlock(&tree->lock);
                return 0;
            }
            cur = cur->right;
        }
    }
}

// 1 found (allocates *out_val; caller free), 0 not found, -1 error
int tree_get(Tree *tree, const uint8_t *key_ptr, size_t key_len,
             uint8_t **out_val, size_t *out_len)
{
    if (!tree || (!key_ptr && key_len > 0) || !out_val || !out_len) return -1;
    if (pthread_rwlock_rdlock(&tree->lock) != 0) return -1;

    Node *cur = tree->root;
    while (cur) {
        int c = key_cmp(key_ptr, key_len, cur->key_ptr, cur->key_len);
        if (c == 0) {
            if (cur->val_len == 0) {
                *out_val = NULL; *out_len = 0;
                pthread_rwlock_unlock(&tree->lock);
                return 1;
            }
            uint8_t *copy = (uint8_t*)malloc(cur->val_len);
            if (!copy) { pthread_rwlock_unlock(&tree->lock); return -1; }
            memcpy(copy, cur->val_ptr, cur->val_len);
            *out_val = copy; *out_len = cur->val_len;
            pthread_rwlock_unlock(&tree->lock);
            return 1;
        }
        cur = (c < 0) ? cur->left : cur->right;
    }

    pthread_rwlock_unlock(&tree->lock);
    return 0;
}

int main(void) {
    Tree tree;
    if (tree_init(&tree) != 0) { fprintf(stderr, "init failed\n"); return 1; }

    const uint8_t key1[] = {0x01, 0x02};
    const uint8_t val1[] = {0xAA, 0xBB, 0xCC};
    if (tree_put(&tree, key1, sizeof key1, val1, sizeof val1) != 0) {
        fprintf(stderr, "put failed\n"); tree_destroy(&tree); return 1;
    }

    uint8_t *out = NULL; size_t out_len = 0;
    int rc = tree_get(&tree, key1, sizeof key1, &out, &out_len);
    if (rc == 1) {
        printf("found value of len %zu\n", out_len);
        free(out);
    } else if (rc == 0) {
        printf("not found\n");
    } else {
        fprintf(stderr, "get error\n");
    }

    tree_destroy(&tree);
    return 0;
}
