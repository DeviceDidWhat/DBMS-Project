17813 student records, key = roll number (8 chars), buffer pool of 20 pages, index files use LRU, sequential scans of the data file use MRU, bulk load fill factor 1.00.

**Index construction** (page counts are for the index file; the data file is shown separately)

| Method | Time (ms) | Index pages accessed (logical R + W) | Logical reads | Logical writes | Physical reads | Physical writes | Data file pages accessed |
|---|---|---|---|---|---|---|---|
| existing file + inserts | 8.3 | 53507 | 35478 | 18029 | 23 | 132 | 453 |
| incremental (empty file) | 10.8 | 53507 | 35478 | 18029 | 65 | 174 | 35173 |
| bulk load (pre-sorted) | 1.5 | 76 | 2 | 74 | 2 | 74 | 454 |
| (bulk load) sorting the data file first | 7.8 | - | - | - | - | - | 35625 |

**Shape of the resulting index**

| Method | Height | Index pages | Leaf pages | Internal pages | Avg. leaf fill | Keys | Record ids |
|---|---|---|---|---|---|---|---|
| existing file + inserts | 2 | 110 | 109 | 1 | 64.4 % | 17810 | 17813 |
| incremental (empty file) | 2 | 110 | 109 | 1 | 64.4 % | 17810 | 17813 |
| bulk load (pre-sorted) | 2 | 72 | 71 | 1 | 98.6 % | 17810 | 17813 |

**Queries on the resulting index** (2000 point queries, 10 % of them for roll numbers that do not exist; 200 range queries of 100 records each; cold buffer pool)

| Index built by | Query | Time (ms) | Index pages accessed | Index pages / query | Index physical reads | Data pages accessed | Data physical reads | Answers checked |
|---|---|---|---|---|---|---|---|---|
| existing file + inserts | point | 5.7 | 7797 | 3.90 | 1833 | 1785 | 1752 | ok |
| existing file + inserts | range | 4.5 | 20660 | 103.30 | 356 | 19933 | 2412 | ok |
| incremental (empty file) | point | 5.8 | 7797 | 3.90 | 1833 | 1785 | 1752 | ok |
| incremental (empty file) | range | 5.2 | 20660 | 103.30 | 356 | 19933 | 2412 | ok |
| bulk load (pre-sorted) | point | 5.2 | 7794 | 3.90 | 1751 | 1785 | 1743 | ok |
| bulk load (pre-sorted) | range | 2.7 | 20599 | 103.00 | 246 | 19933 | 674 | ok |
