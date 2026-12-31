"""Check vk_submit_should_retry in runtime/vk_sync.c asks for GPU memory back mid-wait.

Each submission should request reclamation once after 500 ms of retries.
The next texture submit consumes the request. Actual reclamation is asynchronous.

    python tests/submit_oom_check.py [--cc path/to/clang]
"""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent

HARNESS = r'''
#include <assert.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef enum {
    VK_SUCCESS = 0,
    VK_ERROR_OUT_OF_HOST_MEMORY = -1,
    VK_ERROR_OUT_OF_DEVICE_MEMORY = -2,
    VK_ERROR_DEVICE_LOST = -4,
} VkResult;

static char last_log[512];
static void rt_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(last_log, sizeof last_log, fmt, ap);
    va_end(ap);
}
static int32_t plat_inc32(volatile int32_t *p) { return ++(*p); }
static int oom_requests;
static void rt_oom_request(void) { oom_requests++; }

PRODUCTION

int main(void) {
    // One OOM episode: retried with +20 ms each time, memory asked back once at 500 ms,
    // the wait ends at 5 s.
    int ms = 0;
    int steps = 0;
    VkResult r = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    while (vk_submit_should_retry(r, &ms)) {
        assert(ms % 20 == 0);
        steps++;
        assert(steps < 1000);
    }
    assert(steps == 250 && ms == 5000);            // 5000 / 20
    assert(oom_requests == 1 && strstr(last_log, "asking for GPU memory back"));
    puts("one release per episode passed");

    // Two concurrent counters after a timeout, without an intervening success.
    int other = 0;
    ms = oom_requests = 0;
    for (int i = 0; i < 25; ++i) {
        assert(vk_submit_should_retry(VK_ERROR_OUT_OF_DEVICE_MEMORY, &ms));
        assert(vk_submit_should_retry(VK_ERROR_OUT_OF_HOST_MEMORY, &other));
    }
    assert(ms == 500 && other == 500 && !oom_requests);
    assert(vk_submit_should_retry(VK_ERROR_OUT_OF_DEVICE_MEMORY, &ms) && oom_requests == 1);
    assert(vk_submit_should_retry(VK_ERROR_OUT_OF_HOST_MEMORY, &other) && oom_requests == 2);
    assert(!vk_submit_should_retry(VK_SUCCESS, &ms));
    while (vk_submit_should_retry(VK_ERROR_OUT_OF_HOST_MEMORY, &other)) {}
    assert(oom_requests == 2 && other == 5000);
    puts("independent retries passed");

    // A device loss is not retried and asks for nothing.
    ms = 0;
    oom_requests = 0;
    assert(!vk_submit_should_retry(VK_ERROR_DEVICE_LOST, &ms) && ms == 0 && oom_requests == 0);
    puts("other errors passed");
    return 0;
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--cc", default=shutil.which("clang") or r"C:\msys64\ucrt64\bin\clang.exe")
    args = parser.parse_args()
    source = (ROOT / "runtime/vk_sync.c").read_text(encoding="utf-8")
    i = source.index("#define SUBMIT_RETRY_MS")
    j = source.index("int vk_submit_should_retry(", i)
    k = source.index("\n}\n", j) + 3
    production = source[i:k]
    harness = HARNESS.replace("PRODUCTION", production)
    (ROOT / "build").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="submit-oom-", dir=ROOT / "build") as directory:
        path, exe = Path(directory) / "check.c", Path(directory) / "check.exe"
        path.write_text(harness)
        subprocess.run([args.cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-O1", str(path), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
