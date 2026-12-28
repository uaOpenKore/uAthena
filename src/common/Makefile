.PHONY: sql all
sql all: obj common

obj:
	mkdir -p obj

common: obj/core.o obj/socket.o obj/timer.o obj/db.o obj/plugins.o obj/lock.o \
	obj/nullpo.o obj/malloc.o obj/showmsg.o  obj/strlib.o obj/utils.o \
	obj/grfio.o obj/minicore.o obj/minisocket.o obj/minimalloc.o \
	obj/mapindex.o obj/ers.o obj/cores.o obj/md5calc.o obj/random.o obj/send_worker.o obj/rxthread.o obj/attacklog.o


# [build] Rebuild on ANY header change (see src/map/Makefile): a struct change in socket.h/mmo.h must
# not leave objects compiled against the old layout. ../../Makefile.cache holds the compiler flags, so a
# flag change rebuilds too. `| obj` = order-only: the dir must exist before a compile (parallel `make -j`
# used to race the mkdir), but its mtime never triggers rebuilds.
COMMON_ALL_H = $(wildcard *.h) $(wildcard ../../Makefile.cache)

obj/%.o: %.c $(COMMON_ALL_H) | obj
	$(COMPILE.c) $(OUTPUT_OPTION) $<

obj/mini%.o: %.c $(COMMON_ALL_H) | obj
	$(COMPILE.c) -DMINICORE $(OUTPUT_OPTION) $<


clean:
	rm -rf *.o obj GNUmakefile

HAVESVN = $(shell which svnversion)

ifeq ($(findstring /,$(HAVESVN)), /)
svnversion.h:
	@printf "#define SVNVERSION " > svnversion.h
	@svnversion . >> svnversion.h
	@printf "\n" >> svnversion.h
else
svnversion.h:
	@printf "\n" > svnversion.h
endif

obj/minicore.o: core.c core.h
obj/minisocket.o: socket.c socket.h
obj/minimalloc.o: malloc.c malloc.h

# DO NOT DELETE

obj/core.o: core.c core.h showmsg.h svnversion.h
obj/socket.o: socket.c socket.h mmo.h showmsg.h plugins.h
obj/timer.o: timer.c timer.h showmsg.h
obj/ers.o: ers.c ers.h cbasetypes.h
obj/db.o: db.c db.h showmsg.h ers.h
obj/lock.o: lock.c lock.h showmsg.h
obj/grfio.o: grfio.c grfio.h
obj/nullpo.o: nullpo.c nullpo.h showmsg.h
obj/malloc.o: malloc.c malloc.h showmsg.h
obj/plugins.o: plugins.c plugins.h plugin.h
obj/showmsg.o: showmsg.c showmsg.h
obj/strlib.o: strlib.c strlib.h utils.h
obj/mapindex.o: mapindex.c mapindex.h
obj/utils.o: utils.c utils.h malloc.h showmsg.h mmo.h
obj/md5calc.o: md5calc.c md5calc.h
obj/random.o: random.c random.h cbasetypes.h
obj/send_worker.o: send_worker.c send_worker.h socket.h
mmo.h: cbasetypes.h
	@touch mmo.h
