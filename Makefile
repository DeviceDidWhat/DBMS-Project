# Makefile for DBMS assignment 1 (toyDB: buffering, slotted pages, indexing)
#
#   make          build the three experiment programs into bin/
#   make run      run all three experiments (reads toydb.conf, writes results/)
#   make plots    draw the graphs from the csv files (needs python3 + matplotlib)
#   make check    build and run the original PF / AM test programs and
#                 our test of the bulk loader
#   make clean    remove objects, programs and the files made by the runs

CC      = gcc
PYTHON  = python3

# PF and AM layers are old K&R C, so they need -std=gnu89 on new gcc
STD           = -std=gnu89
OPT           = -O2
LEGACY_CFLAGS = $(STD) $(OPT) -w
CFLAGS        = $(STD) $(OPT) -Wall -Wno-unused-result
INC           = -Ipflayer -Iamlayer -Isplayer -Iexperiments

B = build

PF_OBJ = $(B)/buf.o $(B)/hash.o $(B)/pf.o
AM_OBJ = $(B)/am.o $(B)/amfns.o $(B)/amsearch.o $(B)/aminsert.o \
         $(B)/amstack.o $(B)/amglobals.o $(B)/amscan.o $(B)/amprint.o
NEW_AM = $(B)/ambulk.o
SP_OBJ = $(B)/sp.o $(B)/fixrec.o
EX_OBJ = $(B)/config.o $(B)/util.o

LIBS   = $(EX_OBJ) $(SP_OBJ) $(NEW_AM) $(AM_OBJ) $(PF_OBJ)

PF_HDR = pflayer/pf.h pflayer/pftypes.h
AM_HDR = amlayer/am.h amlayer/ambulk.h $(PF_HDR)
SP_HDR = splayer/sp.h splayer/fixrec.h $(PF_HDR)
EX_HDR = experiments/config.h experiments/util.h

PROGS  = bin/buftest bin/spacetest bin/indextest
TESTS  = bin/testpf bin/amtest1 bin/amtest2 bin/amtest3 bin/testbulk

all: $(PROGS)

dirs:
	@mkdir -p $(B) bin work results

# ---------------- PF layer (modified) ----------------
$(B)/%.o: pflayer/%.c $(PF_HDR) | dirs
	$(CC) $(LEGACY_CFLAGS) $(INC) -c $< -o $@

# ---------------- AM layer ----------------
$(B)/ambulk.o: amlayer/ambulk.c $(AM_HDR) | dirs
	$(CC) $(CFLAGS) $(INC) -c $< -o $@

$(B)/%.o: amlayer/%.c $(AM_HDR) | dirs
	$(CC) $(LEGACY_CFLAGS) $(INC) -c $< -o $@

# ---------------- slotted page / fixed record layer ----------------
$(B)/%.o: splayer/%.c $(SP_HDR) | dirs
	$(CC) $(CFLAGS) $(INC) -c $< -o $@

# ---------------- experiment programs ----------------
$(B)/%.o: experiments/%.c $(EX_HDR) $(SP_HDR) $(AM_HDR) | dirs
	$(CC) $(CFLAGS) $(INC) -c $< -o $@

bin/buftest: $(B)/buftest.o $(LIBS)
	$(CC) -o $@ $^

bin/spacetest: $(B)/spacetest.o $(LIBS)
	$(CC) -o $@ $^

bin/indextest: $(B)/indextest.o $(LIBS)
	$(CC) -o $@ $^

# ---------------- original test programs ----------------
$(B)/testpf.o: pflayer/testpf.c $(PF_HDR) | dirs
	$(CC) $(LEGACY_CFLAGS) $(INC) -c $< -o $@

$(B)/test%.o: amlayer/test%.c amlayer/testam.h $(AM_HDR) | dirs
	$(CC) $(LEGACY_CFLAGS) $(INC) -c $< -o $@

$(B)/misc.o: amlayer/misc.c amlayer/testam.h $(AM_HDR) | dirs
	$(CC) $(LEGACY_CFLAGS) $(INC) -c $< -o $@

bin/testpf: $(B)/testpf.o $(PF_OBJ)
	$(CC) -o $@ $^

bin/amtest%: $(B)/test%.o $(B)/misc.o $(AM_OBJ) $(PF_OBJ)
	$(CC) -o $@ $^

# our test of the bulk loader
$(B)/testbulk.o: amlayer/testbulk.c $(AM_HDR) | dirs
	$(CC) $(CFLAGS) $(INC) -c $< -o $@

bin/testbulk: $(B)/testbulk.o $(NEW_AM) $(AM_OBJ) $(PF_OBJ)
	$(CC) -o $@ $^

# ---------------- running ----------------
run: all
	./bin/buftest   | see results/buftest_output.txt
	./bin/spacetest | see results/spacetest_output.txt
	./bin/indextest | see results/indextest_output.txt

plots:
	$(PYTHON) scripts/plot_results.py

# the old tests create their files in the current directory, so they
# are run inside work/check
check: $(TESTS)
	@rm -rf work/check && mkdir -p work/check
	cd work/check && ../../bin/testpf > testpf.out && tail -n 4 testpf.out
	cd work/check && ../../bin/amtest1 | tail -n 2
	cd work/check && ../../bin/amtest2 | tail -n 2
	cd work/check && ../../bin/amtest3 | tail -n 2
	cd work/check && ../../bin/testbulk

clean:
	rm -rf $(B) bin work

.PHONY: all dirs run plots check clean
