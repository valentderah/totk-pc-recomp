"""Compile production guest file operations with controlled host flush failures.

FS_FLUSH_TEST_SOURCE selects unchanged fs_host.c for before/after comparisons.
"""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
STUBS = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fs.h"
#define CHECK(c) do { if (!(c)) { fprintf(stderr,"failed: %s (line %d)\n",#c,__LINE__); return 1; } } while (0)
#define FILE_BASE 0x200000000ull
#define NMOUNTS 2
#define NFILES 3
enum { M_FREE, M_SAVE, M_TEMP };
typedef struct { int id; uint64_t size; } PlatFile;
typedef struct { uint64_t size; } PlatFileId;
typedef struct { PlatFile *h; int mode, save; } File;
typedef struct { int kind; char name[32]; } Mount;
static PlatFile handles[3]={{1,16},{2,16},{3,16}};
static File files[NFILES];
static Mount mounts[NMOUNTS]={{M_TEMP,"temp"},{M_SAVE,"save"}};
static int lock, held, flush_calls, write_calls, touched, save_calls, fail_id=-1;
static uint32_t save_result;
static void plat_mutex_lock_shared(int *p) { (void)p; held++; }
static void plat_mutex_unlock_shared(int *p) { (void)p; if (--held<0) abort(); }
static int plat_file_fsync(PlatFile *f) { flush_calls++; return f->id!=fail_id; }
static int plat_file_id(PlatFile *f,PlatFileId *out) { out->size=f->size; return 1; }
static int64_t plat_file_pwrite(PlatFile *f,const void *b,uint32_t n,uint64_t off) {
    (void)f; (void)b; (void)off; write_calls++; return n;
}
static void mem_heap_commit(uintptr_t p,uint64_t n) { (void)p; (void)n; }
static void save_touched(void) { touched++; }
static uint32_t save_commit(void) { save_calls++; return save_result; }
static _Noreturn void rt_fatal(const char *s,...) { (void)s; abort(); }
'''
DRIVER = r'''
int main(int argc,char **argv) {
    CHECK(argc==2);
    files[0]=(File){&handles[0],FS_OPEN_WRITE,1};
    files[1]=(File){&handles[1],FS_OPEN_READ,0};
    files[2]=(File){&handles[2],FS_OPEN_WRITE,0};
    int32_t flush=1, no_flush=0;
    if (!strcmp(argv[1],"write-fails")) {
        fail_id=1;
        CHECK(write_file(FILE_BASE,0,"data",4,&flush)!=0);
        CHECK(write_calls==1 && flush_calls==1 && touched==1);
    } else if (!strcmp(argv[1],"flush-fails")) {
        fail_id=1;
        CHECK(flush_file(FILE_BASE)!=0 && flush_calls==1);
    } else if (!strcmp(argv[1],"commit-first-fails") || !strcmp(argv[1],"commit-last-fails")) {
        fail_id=!strcmp(argv[1],"commit-first-fails")?1:3;
        CHECK(commit("temp")!=0);
        CHECK(flush_calls==2 && held==0);
    } else if (!strcmp(argv[1],"success")) {
        CHECK(write_file(FILE_BASE,0,"data",4,&flush)==0);
        CHECK(flush_file(FILE_BASE)==0 && commit("temp")==0);
        CHECK(flush_calls==4 && write_calls==1);
    } else if (!strcmp(argv[1],"no-flush")) {
        fail_id=1;
        CHECK(write_file(FILE_BASE,0,"data",4,NULL)==0);
        CHECK(write_file(FILE_BASE,0,"data",4,&no_flush)==0);
        CHECK(flush_file(FILE_BASE+1)==0 && flush_calls==0);
        CHECK(flush_file(FILE_BASE+NFILES)==FS_R_INVALID_ARGUMENT);
        CHECK(commit("missing")==FS_R_PATH_NOT_FOUND);
    } else if (!strcmp(argv[1],"save-commit")) {
        fail_id=1; save_result=FS_R_INVALID_ARGUMENT;
        CHECK(commit("save")==save_result);
        CHECK(save_calls==1 && flush_calls==0);
    } else return 2;
    CHECK(held==0);
    return 0;
}
'''


def function(source, signature):
    start = source.index(signature)
    at = source.index('{', start)
    depth = 1
    end = at + 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end] + '\n'


class FlushFailureTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cc = shutil.which(os.environ.get('CC', r'C:\msys64\ucrt64\bin\clang.exe' if os.name == 'nt' else 'clang'))
        if not cc:
            raise unittest.SkipTest('C compiler required')
        cls.temp = tempfile.TemporaryDirectory(prefix='totk-fs-flush-')
        cls.addClassCleanup(cls.temp.cleanup)
        folder = Path(cls.temp.name)
        source = Path(os.environ.get('FS_FLUSH_TEST_SOURCE', str(ROOT / 'runtime/fs_host.c'))).read_text(encoding='utf-8')
        body = ''.join(function(source, s) for s in ('static uint32_t commit(', 'static File *file_of(',
                                                    'static uint32_t write_file(', 'static uint32_t flush_file('))
        cfile = folder / 'flush.c'
        cfile.write_text(STUBS + body + DRIVER, encoding='utf-8')
        cls.exe = folder / ('flush.exe' if os.name == 'nt' else 'flush')
        subprocess.run([cc, '-O2', '-Wall', '-Wextra', '-Werror', '-I', str(ROOT / 'runtime'), str(cfile), '-o', str(cls.exe)], check=True)

    def check_case(self, case):
        result = subprocess.run([str(self.exe), case], capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_flushed_write_reports_host_failure(self):
        self.check_case('write-fails')

    def test_explicit_flush_reports_host_failure(self):
        self.check_case('flush-fails')

    def test_non_save_commit_reports_failure_and_unlocks(self):
        for case in ('commit-first-fails', 'commit-last-fails'):
            with self.subTest(case=case):
                self.check_case(case)

    def test_successful_operations_remain_successful(self):
        self.check_case('success')

    def test_unflushed_writes_and_read_only_handles_do_not_flush(self):
        self.check_case('no-flush')

    def test_save_commit_keeps_its_transaction_path(self):
        self.check_case('save-commit')


if __name__ == '__main__':
    unittest.main(verbosity=2)
