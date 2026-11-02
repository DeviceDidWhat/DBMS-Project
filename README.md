# DBMS Assignment 1 - Buffering, Slotted Pages and Indexing on toyDB

Group:

| Name | Roll no. |
|---|---|
| Kavya Bhanvadia | B24CS1097 |
| K Koushik | B24CS1035 |

All three objectives are implemented on top of the toyDB code that was given
(PF layer + AM layer). The results we got, with the graphs and tables and our
observations, are in **REPORT.md**. This file explains the code and how to
build and run it.

---

## 1. Directory layout

```
B24CS1097-B24CS1035/
├── README.md            this file
├── REPORT.md            results, tables, graphs, discussion
├── Makefile             builds everything (see section 3)
├── toydb.conf           all run time parameters (see section 4)
├── data/student.txt     the Student table from data.tar.gz
├── pflayer/             PF layer (paged files + buffer manager)   [modified]
├── amlayer/             AM layer (B+ tree)                         [bulk loader added, 1 bug fix]
├── splayer/             slotted page files + fixed length record files  [new]
├── experiments/         the three experiment programs + config reader  [new]
├── scripts/plot_results.py   draws the graphs from the csv files     [new]
└── results/             output of our run (csv, md tables, png graphs, logs)
```

`make` creates `build/` (object files), `bin/` (programs) and `work/` (the paged
files made by the experiments). None of these are needed in the submission.

---

## 2. What we changed / added

### 2.1 PF layer (`pflayer/`) - Objective 1

* **Buffer pool size is a parameter.** Before, the pool was fixed at
  `PF_MAX_BUFS` (20) at compile time. Now `PF_SetBufPoolSize(n)` sets it at run
  time (default is still 20). It can grow at any time, and shrink as long as
  the pages in use still fit.
* **LRU and MRU replacement, chosen when the file is opened.**
  `PF_OpenFileStrategy(fname, PF_LRU or PF_MRU)` opens a file with a strategy.
  The old `PF_OpenFile(fname)` still works (the AM layer and the old tests use
  it) and uses a default strategy that can be changed with
  `PF_SetDefaultStrategy()`.
  The buffer list in `buf.c` is kept in recency order (head = most recently
  used). When a buffer has to be freed, the strategy of the file asking for
  the page decides the victim:
  * LRU: the least recently used unfixed page in the pool.
  * MRU: the most recently used unfixed page **of the same file**. If that file
    has no page that can be replaced, it falls back to LRU. We first tried
    plain "most recently used page in the pool", but then a file being
    scanned with MRU kept throwing out the index pages that were being used
    at the same time (see REPORT.md, section 3.2), so we restricted it to the
    file's own pages.
* **Dirty flag + explicit call.** Every buffer page has a `dirty` bit (it was
  there before, we kept it). `PF_MarkDirty(fd, page)` marks a fixed page as
  modified; the page is written to disk only when it is replaced or the file
  is closed. The old way (`PF_UnfixPage(fd, page, TRUE)`) also still works.
* **Statistics.** For every open file and for the whole layer we count
  * logical reads  - page requests (every fix of a page),
  * logical writes - page releases where the page had been modified,
  * physical reads / physical writes - pages actually read from / written to the
    unix file,
  * buffer hits / misses and pages allocated.

  Read them with `PF_GetStats(fd, &stats)` (also works right after
  `PF_CloseFile`, so the writes done by the final flush are counted),
  `PF_GetTotalStats()`, `PF_ResetStats(fd)`, `PF_ResetTotalStats()`.
* Small fixes so the code works with a current gcc on 64 bit Linux:
  `<stdlib.h>` instead of `extern char *malloc()`, `%p` for pointers,
  `O_BINARY` (only matters on Windows), new pages are zeroed, and a page taken
  from the free list by `PF_AllocPage` is marked dirty.
* `PF_GetNumPages(fd)` was added (the slotted page layer needs it).

### 2.2 Slotted pages (`splayer/sp.c`, `sp.h`) - Objective 2

Variable length records stored in slotted pages on top of PF.

```
| header | slot 0 | slot 1 | ... |  -> free space <-  | ... rec 1 | rec 0 |
```

* header = number of slots, number of records, start of the record area,
  bytes of deleted records not reclaimed yet. A slot = (offset, length).
* Records are packed from the end of the page, the slot directory grows from
  the front. Record id = (page, slot). For the AM layer it is packed into one
  int as `page << 12 | slot`.
* **Insert** (`SP_InsertRec`): reuses an empty slot if there is one. If the
  contiguous free space is not enough but free space + holes is, the page is
  compacted first. Pages are chosen first-fit using a free space map kept in
  memory (built when the file is opened). `SP_AppendRec` always appends at the
  end of the file; we use it to write a sorted file.
* **Delete** (`SP_DeleteRec`): marks the slot empty. The space becomes a hole
  that is reclaimed on the next compaction of that page. Slots never move, so
  the record ids of other records stay valid.
* **Sequential scan** (`SP_OpenScan` / `SP_ScanNext`): goes through the pages
  in order and returns every live record. It copies each page and unfixes it
  right away, so records can be deleted while scanning.
* `SP_GetRec` fetches one record by id, `SP_GetSpaceInfo` adds up the space used.

`splayer/fixrec.c` is the **static** (fixed length) record manager we compare
against. Each record takes exactly L bytes (shorter ones are padded, longer
ones are cut and counted as truncated). A bitmap in each page marks the used
slots. It has the same operations (insert, delete, get, scan, space info).

### 2.3 AM layer (`amlayer/`) - Objective 3

* `amlayer/ambulk.c` (new): **bulk loading** of a B+ tree from input sorted on
  the key. The leaves are filled left to right up to a fill factor and linked
  as they are written. Then the internal levels are built bottom up from the
  list of (first key, page) of the level below. Every page is written once.
  The pages use exactly the formats of the existing AM code, so
  `AM_OpenIndexScan`, `AM_FindNextEntry`, `AM_InsertEntry` etc. work on a bulk
  loaded index without changes. Usage:

  ```c
  AM_CreateIndex("student.dat", 0, 'c', 8);
  fd = PF_OpenFile("student.dat.0");
  AM_BulkLoadBegin(fd, 'c', 8, 1.0);          /* fill factor 1.0 */
  ... AM_BulkLoadAdd(key, recId) for each entry in key order ...
  AM_BulkLoadEnd();
  ```

  Two things the AM code assumes are respected: the root is the first page of
  the file, and when the root is not a leaf, `GetLeftPageNum()` in `amscan.c`
  takes page 2 as the leftmost leaf. So the root is written into page 0 and
  the leaves start at page 2.
* `AM_GetIndexInfo()` (in the same file) reports height, number of leaf and
  internal pages and how full they are.
* **Two bug fixes in `amscan.c` (`AM_OpenIndexScan`):**
  * it calls `AM_Search`, which pushes every internal node on the global
    `AM_Stack` (50 entries), but only insert and delete ever emptied the
    stack. After about 50 index scans it ran past the end of the array and
    the program crashed. We added `AM_EmptyStack()` after the search.
  * when the key searched for is larger than every key in its leaf, the code
    moved to the next leaf but overwrote the header first, and so unfixed
    the wrong page. The unfix failed, the leaf stayed fixed and the scan
    table entry was never freed; after 20 such lookups (e.g. of roll numbers
    that do not exist) no scan could be opened any more. We now keep the
    next leaf's page number before overwriting the header.
* `amlayer/testbulk.c` (new): bulk loads 20000 keys, inserts 5000 more with
  `AM_InsertEntry` and checks every key with equality scans (run by
  `make check`).
* `amlayer/pf.h` was removed. It was an old copy of `pflayer/pf.h` with
  `PF_PAGE_SIZE` set to 1020, so the AM layer used only a quarter of every
  4096 byte page. Both layers now use `pflayer/pf.h`.
* `am.h`: include guard, `<stdlib.h>` instead of the old malloc/calloc
  externs, error codes for the bulk loader (messages added in `amfns.c`).

### 2.4 Experiment programs (`experiments/`)

| Program | Objective | What it does |
|---|---|---|
| `bin/buftest`   | 1 | page buffering: LRU vs MRU for different read/write mixtures |
| `bin/spacetest` | 2 | slotted pages vs fixed length records on the student table |
| `bin/indextest` | 3 | three ways to build the roll-no index + queries on each |

`config.c` reads `toydb.conf`, `util.c` has the timer, a small random number
generator (so we get the same queries on every machine) and the code that
reads `data/student.txt`.

**buftest.** It makes a file of `BUF_FILE_PAGES` pages and runs
`BUF_NUM_QUERIES` page requests for every pattern (random, hot/cold,
sequential), every strategy (LRU, MRU) and every write percentage in
`BUF_WRITE_PCTS`. A read query fixes a page and checks its contents. A write
query also changes the page and calls `PF_MarkDirty`. LRU and MRU get exactly
the same sequence of queries. A second sweep varies the pool size. At the
end every page is read back and compared with what was written, which checks
that the dirty pages really reach the disk.

**spacetest.** It loads all 17813 student records into a slotted file and
into a fixed length file for each L in `STATIC_MAX_LENGTHS`. Then it scans
the files and compares every record with the input, deletes 1 out of every
`SP_DELETE_EVERY` records, and inserts them again. Space utilization
(record bytes stored / file size) is reported after each step.

**indextest.** Key = roll number (field 2, 8 characters; some roll numbers
have letters, e.g. `96D07001`, so it is a `'c'` key), recId = the record id
in the slotted student file.
1. *existing file*: load the data file, then create the index and insert
   all keys by scanning the file.
2. *incremental*: empty data file and empty index; insert each record and
   then its key.
3. *bulk load*: sort the file on roll number (written as a new pre-sorted
   file; this step is timed separately), then bulk load from it.

For each method it reports build time and page counts, the shape of the
index, and then runs the same point and range queries on all three indexes.
Every answer is checked against the data.

All output goes to `results/` as csv and markdown tables; the console shows
the same numbers.

---

## 3. How to compile and run

Tested on Ubuntu (WSL2) with gcc 15.2 and GNU make 4.4. Any Linux with gcc
and make should do. Python 3 with matplotlib is needed only for the graphs.

```sh
tar -xzf B24CS1097-B24CS1035.tar.gz
cd B24CS1097-B24CS1035

make            # builds bin/buftest, bin/spacetest, bin/indextest
make check      # optional: runs the original testpf / test1-3 and our testbulk
make run        # runs the three experiments, output also saved in results/*_output.txt
make plots      # draws results/*.png from the csv files (needs matplotlib)
```

Or run the programs one at a time (from this directory, because the paths in
`toydb.conf` are relative to it):

```sh
./bin/buftest
./bin/spacetest
./bin/indextest
```

Every program accepts `-c <config file>` and `KEY=VALUE` overrides, for example

```sh
./bin/buftest BUFFER_POOL_SIZE=50 BUF_FILE_PAGES=300
./bin/indextest INDEX_FILL_FACTOR=0.7 BUFFER_POOL_SIZE=10
./bin/spacetest STATIC_MAX_LENGTHS=110,120,150
```

If matplotlib is missing: `pip install matplotlib` (or
`sudo apt install python3-matplotlib`). On Windows, use `make PYTHON=python plots`.

`make clean` removes `build/`, `bin/` and `work/` (not `results/`).

Notes:
* The code is compiled with `-std=gnu89` because the given PF/AM sources are
  K&R style C, which recent gcc versions refuse otherwise. The warnings of the
  old files are turned off (`-w`); our new files compile with `-Wall` without
  warnings.
* Running time is about 3 seconds for all three programs together.
* The programs delete and recreate their files in `work/` on every run, so
  they can be run again any number of times.

---

## 4. Configuration (`toydb.conf`)

| Key | Default | Meaning |
|---|---|---|
| `DATA_FILE` | data/student.txt | student table |
| `WORK_DIR` / `RESULTS_DIR` | work / results | where files are created / results written |
| `BUFFER_POOL_SIZE` | 20 | pages in the buffer pool |
| `DEFAULT_STRATEGY` | LRU | strategy used by `PF_OpenFile()` |
| `RANDOM_SEED` | 1097 | seed for the generated queries |
| `BUF_FILE_PAGES` | 100 | pages in the buffer test file |
| `BUF_NUM_QUERIES` | 20000 | page requests per run |
| `BUF_WRITE_PCTS` | 0,10,...,100 | write percentages (x axis of the graph) |
| `BUF_PATTERNS` | random,hotcold,sequential | access patterns to run |
| `BUF_HOT_PAGES_PCT` / `BUF_HOT_ACCESS_PCT` | 20 / 80 | hot/cold: 80 % of requests go to 20 % of the pages |
| `BUF_SWEEP_POOL_SIZES` / `BUF_SWEEP_WRITE_PCT` | 5..100 / 30 | pool size sweep |
| `STATIC_MAX_LENGTHS` | 64,96,100,108,128,160,200,256 | record lengths for static management |
| `SP_DELETE_EVERY` | 3 | delete 1 out of every 3 records in the delete test |
| `SCAN_STRATEGY` | MRU | strategy for files that are scanned sequentially |
| `INDEX_STRATEGY` | LRU | strategy for index files |
| `INDEX_FILL_FACTOR` | 1.0 | how full the bulk loader makes the nodes |
| `INDEX_POINT_QUERIES` / `INDEX_RANGE_QUERIES` / `INDEX_RANGE_SIZE` | 2000 / 200 / 100 | query workload |
| `INDEX_MISSING_PCT` | 10 | % of point queries for roll numbers that do not exist |

---

## 5. New interface functions (summary)

PF layer (`pflayer/pf.h`):
```c
int  PF_OpenFileStrategy(char *fname, int strategy);   /* PF_LRU / PF_MRU */
int  PF_SetDefaultStrategy(int strategy);
int  PF_SetBufPoolSize(int nbufs);
int  PF_GetBufPoolSize(void);
int  PF_MarkDirty(int fd, int pagenum);
int  PF_GetNumPages(int fd);
int  PF_GetStats(int fd, PFstats *stats);
int  PF_ResetStats(int fd);
void PF_GetTotalStats(PFstats *stats);
void PF_ResetTotalStats(void);
```

Slotted pages (`splayer/sp.h`):
```c
SP_CreateFile, SP_DestroyFile, SP_OpenFile(fname, strategy), SP_CloseFile,
SP_InsertRec, SP_AppendRec, SP_DeleteRec, SP_GetRec,
SP_OpenScan, SP_ScanNext, SP_CloseScan, SP_GetSpaceInfo
```
Fixed length records (`splayer/fixrec.h`): the same with the `FR_` prefix.

AM layer (`amlayer/ambulk.h`):
```c
int AM_BulkLoadBegin(int fileDesc, char attrType, int attrLength, double fillFactor);
int AM_BulkLoadAdd(char *value, int recId);
int AM_BulkLoadEnd(void);
int AM_GetIndexInfo(int fileDesc, AMindexInfo *info);
```
