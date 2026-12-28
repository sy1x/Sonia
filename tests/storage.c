#include "fs.h"
#include "machine.h"
#include "text.h"

#define CHECK(expr) do { if (!(expr)) panic(#expr); } while (0)

extern void wait_for_input_batch(void);

void storage_test(void) {
    struct node *home = fs_find(fs_root(), "/user");
    struct file *a, *b;
    CHECK(fs_create(home, "sample", "abcdef") == OK);
    CHECK(fs_open(home, "sample", true, &a) == OK);
    CHECK(fs_open(home, "sample", false, &b) == OK);
    CHECK(fs_seek(a, 2) == OK);
    CHECK(fs_write(a, "XY") == OK);
    CHECK(fs_write(b, "overwrite") == READ_ONLY);
    CHECK(fs_seek(b, 7) == INVALID);
    CHECK(fs_move(home, "sample", "renamed") == OK);
    CHECK(fs_remove(home, "renamed") == BUSY);
    char buf[8] = {0};
    CHECK(fs_read(a, buf, 2) == 2 && equal(buf, "ef"));
    CHECK(fs_read(b, buf, 6) == 6 && equal(buf, "abXYef"));
    CHECK(fs_read(b, buf, 1) == 0);
    fs_close(a);
    fs_close(b);
    CHECK(fs_remove(home, "renamed") == OK);
    static char text[4096];
    for (unsigned i = 0; i < sizeof text - 1; ++i) text[i] = 'a' + i % 26;
    CHECK(fs_create(home, "large", text) == OK);
    CHECK(fs_open(home, "large", true, &a) == OK);
    CHECK(fs_seek(a, 4095) == OK);
    CHECK(fs_write(a, "tail") == OK);
    CHECK(fs_seek(a, 4094) == OK);
    CHECK(fs_read(a, buf, sizeof buf) == 5 && buf[0] == text[4094]);
    buf[5] = 0;
    CHECK(equal(buf + 1, "tail"));
    static char full[FS_TEXT_MAX + 1];
    for (size_t i = 0; i < FS_TEXT_MAX; ++i) full[i] = 'x';
    CHECK(fs_create(home, "large", full) == OK);
    CHECK(fs_seek(a, FS_TEXT_MAX - 1) == OK);
    CHECK(fs_write(a, "xx") == NO_SPACE);
    CHECK(fs_read(a, buf, sizeof buf) == 1 && buf[0] == 'x');
    fs_close(a);
    CHECK(fs_create(home, "large", text) == OK);
    log_text("handles passed\n");
    wait_for_input_batch();
}
