# DBMS Assignment 1 - Report

Kavya Bhanvadia (B24CS1097), K Koushik (B24CS1035)

How the code is organised and how to run it is in README.md. This file has
the results. All numbers below come from one run of `make run` with the
`toydb.conf` in this folder (Ubuntu on WSL2, gcc 15.2, page size 4096 bytes,
buffer pool of 20 pages unless stated otherwise). The raw outputs are in
`results/` (`*.csv`, `*_output.txt`) and the graphs can be redrawn with
`make plots`. The page counts are exactly reproducible (fixed seed, our own
random number generator). The times are wall clock times and change a bit
from run to run.

---

## 1. Objective 1: page buffering with LRU and MRU

### 1.1 What we built

* Buffer pool size is a run time parameter (`PF_SetBufPoolSize`).
* Replacement strategy is chosen per file when it is opened
  (`PF_OpenFileStrategy(name, PF_LRU / PF_MRU)`).
  * LRU replaces the least recently used unfixed page in the pool.
  * MRU replaces the most recently used unfixed page *of the same file*, and
    falls back to LRU if that file has none (why: section 3.2).
* Every buffer page has a dirty flag. `PF_MarkDirty(fd, page)` sets it, and a
  dirty page is written back only when it is evicted or the file is closed.
* Statistics per file and in total: logical reads (page requests), logical
  writes (page releases after a modification), physical reads and writes
  (actual disk I/O), hits and misses.

### 1.2 Experiment

A file of 100 pages, 20000 page requests ("queries") per run, pool of 20
pages, so at most 20 % of the file fits in memory. A read query fixes a page
and checks its contents. A write query also increments a counter on the page
and calls `PF_MarkDirty`. The x axis is the share of write queries (0 to
100 %). We used three access patterns:

* **random**: every page equally likely;
* **hotcold**: 80 % of the queries go to 20 % of the pages;
* **sequential**: pages 0..99 over and over (repeated file scans).

LRU and MRU get exactly the same queries. Every run starts with an empty
pool and ends with closing the file, so the final flush of dirty pages is
counted. After all the runs, every page is read back and its counter is
compared with the number of writes made to it. All 100 pages matched, so
the dirty pages really did reach the disk.

### 1.3 Graphs

Statistics vs read/write mixture, one figure per access pattern.

How to read them:
- LRU is the thick solid blue line and MRU is the thin dashed orange line
  with hollow squares. Where the two strategies give the same number you
  can see the orange dashes running inside the blue line. When the two are
  within 3 % of each other the panel also says so, with the largest gap.
- The first panel has only one line for logical reads and one for logical
  writes. Both strategies are run on exactly the same query sequence, so
  their logical I/O is identical and two separate lines would just lie on
  top of each other.
- Physical reads and the hit ratio are flat across the write %. A write
  query fetches the same page a read query would, it only marks it dirty,
  so the write % changes how many pages get written back but not which
  pages are read.
- The last panel shows MRU minus LRU for total physical I/O. Small
  differences, like the random pattern's, are easier to see there than on
  the line charts.

![random](results/buffer_random.png)

![hotcold](results/buffer_hotcold.png)

![sequential](results/buffer_sequential.png)

Total physical I/O for all three patterns side by side:

![summary](results/buffer_mix_summary.png)

We also varied the pool size (30 % writes):

![pool size](results/buffer_poolsize.png)

### 1.4 Numbers at 30 % writes (pool = 20 pages)

| Pattern | Strategy | Logical reads | Logical writes | Physical reads | Physical writes | Total physical I/O | Hit ratio |
|---|---|---|---|---|---|---|---|
| random | LRU | 20000 | 5958 | 16060 | 5546 | 21606 | 19.7 % |
| random | MRU | 20000 | 5958 | 15887 | 5549 | 21436 | 20.6 % |
| hotcold | LRU | 20000 | 5958 | 8566 | 3956 | 12522 | 57.2 % |
| hotcold | MRU | 20000 | 5958 | 15804 | 5525 | 21329 | 21.0 % |
| sequential | LRU | 20000 | 5958 | 20000 | 5958 | 25958 | 0.0 % |
| sequential | MRU | 20000 | 5958 | 16180 | 4921 | 21101 | 19.1 % |

### 1.5 Observations

* **Logical counts do not depend on the strategy.** The number of pages
  requested is always 20000 and logical writes grow linearly with the write
  share. Only the physical I/O changes with the replacement policy.
* **Physical reads do not depend on the write share**, only on the pattern
  and the policy. A write query needs the page in memory just like a read.
  Physical writes grow with the write share. At 100 % writes they equal the
  physical reads, because every page that is brought in gets dirtied and
  must be written once when it leaves.
* **Physical writes are lower than logical writes** whenever a page is hit
  more than once while in the pool: several updates are absorbed by one
  write. This shows most clearly for hotcold with LRU (5958 logical vs 3956
  physical writes at 30 %).
* **random:** LRU and MRU are almost the same, with a hit ratio of about
  pool / file = 20 %. If there is no locality, no policy can do better.
* **hotcold:** LRU is much better (57 % vs 21 % hits, 41 % less physical
  I/O). LRU keeps the hot pages in the pool; MRU throws out exactly the page
  that was just used, which is usually a hot one.
* **sequential:** this is the case MRU is meant for. With LRU, every request
  is a miss (0 % hits), since a page is evicted just before the scan comes
  back to it ("sequential flooding"). MRU keeps 19 pages fixed in place and
  cycles one buffer, so it gets (20-1)/100 = 19 % hits. The pool size graph
  shows this even more clearly. With LRU, physical I/O stays flat until the
  whole file fits (100 pages); with MRU it falls steadily as the pool grows.
* So the right policy depends on the access pattern. That is why the
  strategy is chosen per file: a file read sequentially (a scan) should use
  MRU, while index pages and other files with reuse should use LRU.

---

## 2. Objective 2: slotted pages vs static records

### 2.1 Setup

The Student table has 17813 records (we skip the title line and the empty
line at the end), 91 to 108 bytes long, average 98.7 bytes, 1 759 011 bytes
in total. A record is stored as its text line.

* **Slotted pages:** 8 byte page header plus a 4 byte slot (offset, length)
  per record. Deleted records leave a hole, which is reclaimed by compacting
  the page when an insert needs the space.
* **Static (fixed length) records:** every record takes exactly L bytes, plus
  one bit in the page's bitmap. Records longer than L have to be cut.

Space utilization = bytes of record data stored / (pages x 4096).

### 2.2 Results after loading all records

| Scheme | Max record length (L) | Records / page | Pages | Truncated records | Bytes lost | Data stored (bytes) | Overhead (bytes) | Wasted (bytes) | Space utilization |
|---|---|---|---|---|---|---|---|---|---|
| slotted (variable) | variable | ~39 | 453 | 0 | 0 | 1759011 | 74876 | 21601 | 94.80 % |
| static (fixed) | 64 | 63 | 283 | 17813 | 618979 | 1140032 | 4528 | 14608 | 98.35 % |
| static (fixed) | 96 | 42 | 425 | 14321 | 51785 | 1707226 | 5950 | 27624 | 98.07 % |
| static (fixed) | 100 | 40 | 446 | 5749 | 10461 | 1748550 | 5798 | 72468 | 95.72 % |
| static (fixed) | 108 | 37 | 482 | 0 | 0 | 1759011 | 6266 | 208995 | 89.10 % |
| static (fixed) | 128 | 31 | 575 | 0 | 0 | 1759011 | 6900 | 589289 | 74.69 % |
| static (fixed) | 160 | 25 | 713 | 0 | 0 | 1759011 | 8556 | 1152881 | 60.23 % |
| static (fixed) | 200 | 20 | 891 | 0 | 0 | 1759011 | 9801 | 1880724 | 48.20 % |
| static (fixed) | 256 | 15 | 1188 | 0 | 0 | 1759011 | 11880 | 3095157 | 36.15 % |

(Overhead = page headers + slot directory or bitmap. Wasted = padding inside
fixed slots, unused slots, and free space left at the end of pages.)

![space](results/space_utilization.png)

### 2.3 Delete and re-insert

1 out of every 3 records (5938 records) was deleted, and then the same
records were inserted again:

| Scheme | L | Pages (loaded) | Util. | Pages (after delete) | Util. | Pages (after re-insert) | Util. | Insert time (ms) | Scan time (ms) | Pages read by scan |
|---|---|---|---|---|---|---|---|---|---|---|
| slotted | variable | 453 | 94.80 % | 453 | 63.19 % | 454 | 94.59 % | 2.2 | 1.1 | 453 |
| static | 100 | 446 | 95.72 % | 446 | 63.81 % | 446 | 95.72 % | 2.4 | 1.4 | 446 |
| static | 108 | 482 | 89.10 % | 482 | 59.39 % | 482 | 89.10 % | 2.4 | 1.9 | 482 |
| static | 128 | 575 | 74.69 % | 575 | 49.79 % | 575 | 74.69 % | 2.6 | 2.0 | 575 |
| static | 256 | 1188 | 36.15 % | 1188 | 24.10 % | 1188 | 36.15 % | 4.7 | 2.8 | 1188 |

(all rows are in `results/space_utilization.md`)

In every case, all records were read back by scan and by record id and
compared with the input. Everything matched; for the static files the
comparison was with the truncated version of the record.

### 2.4 Observations

* For static management, the choice of L is a trade-off you cannot avoid.
  If L is smaller than the longest record (64, 96 and 100 here), the
  utilization looks very high, but records get cut and data is lost: 5749
  records lose bytes even at L = 100. If L is large enough for every record
  (L >= 108), each record wastes L minus its real length. Utilization drops
  from 89 % at L = 108 to 36 % at L = 256.
* Even the best safe choice, L = 108 (exactly the longest record), needs 482
  pages against 453 for slotted pages, and stays at 89.1 % against 94.8 %.
  It only works this well because we looked at the data first. With a
  "reasonable" schema value like 128 or 256, static storage needs 1.3x to
  2.6x the pages.
* The slotted page cost is the slot directory (4 bytes per record) plus the
  page header, about 4 % of the space here, and it never loses data.
* Utilization drops after deleting in both schemes, since the pages stay
  allocated. The slotted file fills the holes again on re-insertion by
  compacting pages (453 -> 454 pages; the one extra page is because an
  insert asks for a free slot entry to be safe, even when an empty slot
  could be reused). For static files a freed slot fits any record, so
  re-insertion gives back exactly the same file.
* Scans cost one page read per page, so a scan of the slotted file reads
  fewer pages than any static file that stores the data without loss.
* This data set is close to the best case for static records, because
  every line has the same 16 fields and the lengths only vary from 91 to 108
  bytes. With real names and addresses, the spread (and the waste) would be
  much bigger.

---

## 3. Objective 3: building the roll-no index

### 3.1 Setup

The index is an AM layer B+ tree on the roll number. The key is 8
characters, since some roll numbers contain letters (e.g. `96D07001`). The
record id is the (page, slot) of the record in a slotted Student file. Three
roll numbers occur twice, so there are 17810 distinct keys for 17813
records. Index files use LRU. Sequential scans of the data file use MRU.

1. **Existing file + inserts**: the data file is already loaded. The index
   is created and filled in one go by scanning the file and calling
   `AM_InsertEntry` for every record.
2. **Incremental**: empty data file, empty index; each record is inserted in
   the file and then its key in the index.
3. **Bulk load**: the file is first sorted on roll number and written out as
   a pre-sorted file (timed separately). Then the tree is built bottom up:
   leaves are filled left to right and linked, and the internal levels are
   built from the first keys of the level below (`amlayer/ambulk.c`, fill
   factor 1.0).

### 3.2 Index construction

| Method | Time (ms) | Index pages accessed (logical R + W) | Logical reads | Logical writes | Physical reads | Physical writes | Data file pages accessed |
|---|---|---|---|---|---|---|---|
| existing file + inserts | 8.3 | 53507 | 35478 | 18029 | 23 | 132 | 453 |
| incremental (empty file) | 10.8 | 53507 | 35478 | 18029 | 65 | 174 | 35173 |
| bulk load (pre-sorted) | 1.5 | 76 | 2 | 74 | 2 | 74 | 454 |
| + sorting the file first (bulk load only) | 7.8 | - | - | - | - | - | 35625 |

| Method | Height | Index pages | Leaf pages | Internal pages | Avg. leaf fill | Keys | Record ids |
|---|---|---|---|---|---|---|---|
| existing file + inserts | 2 | 110 | 109 | 1 | 64.4 % | 17810 | 17813 |
| incremental (empty file) | 2 | 110 | 109 | 1 | 64.4 % | 17810 | 17813 |
| bulk load (pre-sorted) | 2 | 72 | 71 | 1 | 98.6 % | 17810 | 17813 |

### 3.3 Queries on the three indexes

2000 point queries (10 % of them for roll numbers that do not exist), and
200 range queries "roll >= x" that fetch the next 100 records. Each query
fetches the records too, and every answer was checked. All three indexes
gave correct answers, and a full scan of each returned all 17813 entries in
order.

| Index built by | Query | Time (ms) | Index pages accessed | Index pages / query | Index physical reads | Data pages accessed | Data physical reads |
|---|---|---|---|---|---|---|---|
| existing file + inserts | point | 5.7 | 7797 | 3.90 | 1833 | 1785 | 1752 |
| existing file + inserts | range | 4.5 | 20660 | 103.30 | 356 | 19933 | 2412 |
| incremental (empty file) | point | 5.8 | 7797 | 3.90 | 1833 | 1785 | 1752 |
| incremental (empty file) | range | 5.2 | 20660 | 103.30 | 356 | 19933 | 2412 |
| bulk load (pre-sorted) | point | 5.2 | 7794 | 3.90 | 1751 | 1785 | 1743 |
| bulk load (pre-sorted) | range | 2.7 | 20599 | 103.00 | 246 | 19933 | 674 |

### 3.4 Observations

* **Methods 1 and 2 build the same tree.** The AM layer has no special "build
  from a file" operation, so method 1 is also one `AM_InsertEntry` per
  record, with the keys in the same (file) order. That is why the logical
  page counts and the final trees are identical: about 2 page reads per
  insert (root + leaf), 1 write per insert, plus the splits. They differ
  only in what else is competing for the 20 buffer pages. In method 2 every
  record insert also touches a data page (35173 data page accesses vs 453
  for one scan), so the index has more physical I/O (65/174 vs 23/132) and
  the build is slower.
* **MRU only on the file's own pages.** In our first version, MRU replaced the
  most recently used page in the whole pool. With that, method 1 had 501
  physical reads and 610 physical writes on the index. The scan of the data
  file kept evicting the index page that had just been used, because that
  was the most recently used page. After restricting MRU to the scanned
  file's own pages, this fell to 23 and 132. The scan now recycles a single
  buffer and leaves the index pages alone.
* **Bulk loading is far cheaper.** It needs 76 index page accesses instead of
  53507 (about 700 times fewer), every index page is written exactly once,
  and nothing is read back. The index build itself took 1.5 ms instead of
  8 to 11 ms. The cost moves into the sort. Here the table fits in memory
  (about 1.7 MB), so the sort is cheap. Sorting plus bulk loading (9.3 ms)
  is about the same as method 1 (8.3 ms) and still faster than method 2
  (10.8 ms). If the file is already sorted, as the assignment assumes, only
  the 1.5 ms part is needed. For a file that does not fit in memory, the
  sort would be an external merge sort, but it would still read and write
  each data page only a few times, while inserting one by one does a
  root-to-leaf search for every record.
* **The bulk loaded tree is smaller.** Its leaves are 98.6 % full and it has 72
  pages, against 64.4 % and 110 pages after one-by-one inserts. One-by-one
  insertion splits leaves 50/50, so leaves stay between half and completely
  full.
* **Point queries cost about the same on all three.** All trees have height 2,
  and a point lookup reads about 4 index pages: page 0 (read again by
  `GetLeftPageNum`), root, leaf, and the leaf again in `AM_FindNextEntry`.
  The smaller bulk loaded index gets a few more buffer hits (1751 vs 1833
  physical reads).
* **Range queries gain the most.** A bulk loaded leaf holds about 251 keys
  against about 163, so a range of 100 keys touches fewer leaves, and the
  smaller index stays in the pool better (246 vs 356 index physical reads). The data file built for the bulk load is sorted
  on the key, so the 100 records of a range sit on 3 or 4 neighbouring data
  pages instead of being spread over the whole file. That brings data page
  reads down from 2412 to 674, and the time from 4.5 to 2.7 ms.
* **Fill factor.** With `INDEX_FILL_FACTOR=1.0`, the first insert into a leaf
  after the bulk load splits it. If more inserts are expected, a lower fill
  factor leaves room. With 0.7 (`./bin/indextest INDEX_FILL_FACTOR=0.7`)
  we got 102 pages (69.5 % leaf fill), 104 index page writes, and the range
  queries read 300 index pages physically (246 at 1.0, 356 for the
  one-by-one tree). That is close to the one-by-one tree in size, but the build
  is still about 500 times cheaper. Our test `make check` (testbulk) bulk
  loads 20000 keys with full leaves and then inserts 5000 more with
  `AM_InsertEntry`, to check that the AM code handles a bulk loaded tree
  correctly.

---

## 4. Problems we found in the given code

While testing we ran into a few problems in the provided toyDB code and fixed them:

1. `amlayer/pf.h` was an old copy of the PF header with
   `PF_PAGE_SIZE = 1020`, while the PF layer used 4096. So the B+ tree used
   only the first 1020 bytes of each page. We removed the copy so that both
   layers use `pflayer/pf.h`.
2. `AM_OpenIndexScan` never emptied the global stack that `AM_Search` fills.
   The stack has 50 entries, so a program that opens more than about 50
   index scans crashes (we found it with AddressSanitizer). Fixed in
   `amscan.c`.
3. In `AM_OpenIndexScan`, when the search key is larger than every key in
   its leaf, the code overwrote the leaf header with the next leaf's header,
   and then unfixed (and jumped to) the leaf *after* that one. The unfix
   failed, so the leaf page stayed fixed and the scan table slot was never
   freed. After 20 such lookups (for example, of roll numbers that do not
   exist), every scan failed. Fixed in `amscan.c`.
4. `PF_AllocPage`, when reusing a page from the free list, did not mark the
   page dirty, although it changes the page header.
5. Portability: the old `extern char *malloc()` declarations clash with the
   system headers, and pointers were printed with `%d`. The old K&R code
   needs `-std=gnu89` to compile with current gcc.

---

## 5. Limitations

* There is one buffer pool shared by all files, as in the original code.
  The strategy belongs to the file that needs a free buffer, not to the
  page being replaced.
* The slotted page layer keeps its free space map in memory and rebuilds it
  when a file is opened, by reading every page once.
* The sort before bulk loading is done in memory, which is fine for this
  table (about 1.7 MB). A larger file would need an external sort.
* The bulk loader expects a newly created index (from `AM_CreateIndex`), and
  it keeps the page numbering the AM layer assumes: root at page 0 and
  leftmost leaf at page 2.
