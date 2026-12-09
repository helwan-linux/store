/* Unit tests for logic.c - needs only glib. Run: make test */
#include "logic.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int failures = 0;
static int checks = 0;

#define CHECK(cond) do { checks++; if (!(cond)) { failures++; \
    fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } } while (0)

static void test_categories(void)
{
    CHECK(logic_classify("vlc", "Multi-platform MPEG, VCD/DVD, and DivX player") & CAT_MULTIMEDIA);
    CHECK(logic_classify("git", "the fast distributed version control system") & CAT_DEVELOPMENT);
    CHECK(logic_classify("libreoffice-fresh", "LibreOffice branch which contains new features") & CAT_OFFICE);
    CHECK(logic_classify("steam", "Valve's digital software delivery system") & CAT_GAMES);
    CHECK(logic_classify("firefox", "Fast, Private & Safe Web Browser") & CAT_INTERNET);
    CHECK(logic_classify("gimp", "GNU Image Manipulation Program") & CAT_GRAPHICS);
    CHECK(logic_classify("htop", "Interactive process viewer") & CAT_SYSTEM);
    CHECK(logic_classify("some-game", "A fun arcade game") & CAT_GAMES);
    CHECK(logic_classify("gst-plugins-good", "Multimedia graphics framework - good plugins") & CAT_MULTIMEDIA);

    /* The old substring matcher got all of these wrong. */
    CHECK(logic_classify("digital-clock", "A digital clock widget") == 0);
    CHECK(logic_classify("libgit2", "A linkable library for Git") == 0);
    CHECK(logic_classify("python-requests", "Python HTTP for Humans") == 0);
    CHECK(logic_classify("lib32-glibc", "GNU C Library (32-bit)") == 0);
    CHECK(logic_classify("ttf-dejavu", "Font family based on Bitstream Vera") == 0);
    CHECK(logic_classify("qemu", "A generic and open source machine emulator") == 0);
    CHECK(!(logic_classify("libgit2", "git library") & CAT_DEVELOPMENT));
    CHECK(!(logic_classify("imagine-nothing", "Whatever") & CAT_GRAPHICS));

    CHECK(logic_classify(NULL, NULL) == 0);
    CHECK(logic_classify("", "x") == 0);
    CHECK(logic_classify("foo", NULL) == 0);

    CHECK(strcmp(logic_category_label(0), "Multimedia") == 0);
    CHECK(strcmp(logic_category_label(99), "") == 0);
    CHECK(logic_category_bit(2) == CAT_DEVELOPMENT);
    CHECK(logic_category_bit(-1) == 0);
}

static void test_progress(void)
{
    CHECK(logic_progress_update("resolving dependencies...", 5) == 10);
    CHECK(logic_progress_update("checking package integrity", 20) == 55);

    /* never backwards */
    CHECK(logic_progress_update("checking keys in keyring", 90) == 90);
    CHECK(logic_progress_update("", 42) == 42);
    CHECK(logic_progress_update(NULL, 42) == 42);

    /* install counters: 75 + ((n-1)+pct/100)/m*22 */
    CHECK(logic_progress_update("(2/4) installing foo      [######] 50%", 70) == 83);
    CHECK(logic_progress_update("(4/4) installing foo      [######] 100%", 70) == 97);
    CHECK(logic_progress_update("(1/1) removing foo        [######] 100%", 10) == 97);

    /* a counter line that is not an install step must not use its % */
    CHECK(logic_progress_update("(1/1) checking keys in keyring  [####] 100%", 10) == 50);

    /* download lines */
    CHECK(logic_progress_update(" foo-1.0-1-x86_64  1.2 MiB  3.4 MiB/s 00:00 [###] 100%", 20) == 50);
    CHECK(logic_progress_update(" foo-1.0-1-x86_64  1.2 MiB  3.4 MiB/s 00:00 [#--] 50%", 20) == 40);

    /* never reaches 100 by itself */
    CHECK(logic_progress_update(":: Running post-transaction hooks...", 98) == 98);
    CHECK(logic_progress_update("(9/9) installing x [###] 100%", 99) == 99);

    /* monotonic through a realistic run */
    const char *run[] = {
        "resolving dependencies...", "looking for conflicting packages...",
        "Packages (2) a-1  b-1", "Total Download Size:   3.00 MiB",
        ":: Retrieving packages...", " a-1  1 MiB  1 MiB/s 00:01 [###] 100%",
        "(1/2) checking keys in keyring [###] 100%",
        "(2/2) checking package integrity [###] 100%",
        "(1/2) loading package files [###] 100%",
        "(1/2) checking for file conflicts [###] 100%",
        "(1/2) checking available disk space [###] 100%",
        ":: Processing package changes...",
        "(1/2) installing a [###] 100%", "(2/2) installing b [###] 100%",
        ":: Running post-transaction hooks...", NULL
    };
    int p = 5;
    for (int i = 0; run[i]; i++) {
        int np = logic_progress_update(run[i], p);
        CHECK(np >= p);
        CHECK(np <= 99);
        p = np;
    }
    CHECK(p == 97);
}

static void test_protected(void)
{
    CHECK(logic_is_protected("linux", NULL));
    CHECK(logic_is_protected("linux-lts", NULL));
    CHECK(logic_is_protected("linux-cachyos", NULL));
    CHECK(!logic_is_protected("linux-headers", NULL));
    CHECK(!logic_is_protected("linux-lts-headers", NULL));
    CHECK(logic_is_protected("pacman", NULL));
    CHECK(logic_is_protected("glibc", NULL));
    CHECK(logic_is_protected("hel-store", NULL));
    CHECK(!logic_is_protected("vlc", NULL));
    CHECK(!logic_is_protected("firefox", NULL));
    CHECK(!logic_is_protected(NULL, NULL));
    CHECK(!logic_is_protected("", NULL));

    char path[] = "/tmp/hel-store-test-protected-XXXXXX";
    int fd = mkstemp(path);
    CHECK(fd >= 0);
    if (fd >= 0) {
        const char *content = "# comment\n\n  my-critical-app  \nother\n";
        CHECK(write(fd, content, strlen(content)) == (ssize_t)strlen(content));
        close(fd);
        CHECK(logic_is_protected("my-critical-app", path));
        CHECK(logic_is_protected("other", path));
        CHECK(!logic_is_protected("comment", path));
        CHECK(!logic_is_protected("my-critical", path));
        unlink(path);
    }
    CHECK(!logic_is_protected("my-critical-app", "/nonexistent/file"));
}

static void test_format(void)
{
    char *s = logic_format_size(1536 * 1024);
    CHECK(s && strstr(s, "MiB"));
    g_free(s);
    s = logic_format_size(-5);
    CHECK(s != NULL);
    g_free(s);
}

int main(void)
{
    test_categories();
    test_progress();
    test_protected();
    test_format();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
