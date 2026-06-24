#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/mman.h>
#include <unistd.h>

int main(int argc, char **argv) {
    size_t n = 2 * 1024 * 1024; /* 16MB */
    size_t page_size = 2 * 1024 * 1024;
    size_t alloc_size = page_size;

    printf("Trying MAP_HUGETLB for %zu MB...\n", alloc_size / (1024*1024));

    void *map = mmap(NULL, alloc_size, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS | MAP_HUGETLB,
                     -1, 0);
    if (map == MAP_FAILED) {
        perror("MAP_HUGETLB failed");
        return 1;
    }
    printf("mmap succeeded at %p\n", map);

    /* Write a pattern */
    volatile uint64_t *v = (volatile uint64_t *)map;
    for (size_t i = 0; i < alloc_size / sizeof(uint64_t); i++)
        v[i] = i;

    /* Read back and verify */
    int ok = 1;
    for (size_t i = 0; i < alloc_size / sizeof(uint64_t); i++) {
        if (v[i] != i) {
            printf("ERROR at %zu: got %lu expected %zu\n", i, (unsigned long)v[i], i);
            ok = 0;
            break;
        }
    }
    if (ok) printf("All %zu elements verified OK\n", alloc_size / sizeof(uint64_t));

    /* Check smaps — target the specific VMA */
    char cmd[256];
    snprintf(cmd, sizeof(cmd), "grep -A20 '%p' /proc/%d/smaps | head -25",
             map, getpid());
    system(cmd);
    
    printf("\nAlso checking HugePage stats:\n");
    snprintf(cmd, sizeof(cmd), "grep -i huge /proc/%d/smaps | head -10", getpid());
    system(cmd);

    munmap(map, alloc_size);
    printf("Done\n");
    return 0;
}
