# [build] Link target = the real output file (see src/char_sql/Makefile).
all sql: ../../login-server_sql

COMMON_OBJ = ../common/obj/core.o ../common/obj/socket.o ../common/obj/send_worker.o ../common/obj/rxthread.o ../common/obj/timer.o \
	../common/obj/db.o ../common/obj/plugins.o ../common/obj/lock.o \
	../common/obj/malloc.o ../common/obj/showmsg.o ../common/obj/utils.o \
	../common/obj/strlib.o ../common/obj/grfio.o \
	../common/obj/mapindex.o ../common/obj/ers.o ../common/obj/cores.o ../common/obj/md5calc.o ../common/obj/random.o ../common/obj/attacklog.o
COMMON_H = ../common/core.h ../common/socket.h ../common/timer.h ../common/mmo.h \
	../common/version.h ../common/db.h ../common/plugins.h ../common/lock.h \
	../common/malloc.h ../common/showmsg.h ../common/utils.h ../common/strlib.h \
	../common/grfio.h ../common/mapindex.h \
	../common/md5calc.h

# [build] Rebuild on ANY login or common header change, or a compiler-flag change (Makefile.cache) -- see
# src/map/Makefile.
LOGIN_ALL_H = $(wildcard *.h) $(wildcard ../common/*.h) $(wildcard ../../Makefile.cache)

%.o: %.c $(LOGIN_ALL_H)
	$(COMPILE.c) $(OUTPUT_OPTION) $<

../../login-server_sql: login.o async_db.o char_async_load.o $(COMMON_OBJ)
	$(CC) -o $@ $^ $(LIB_S)

clean:
	rm -f *.o ../../login-server_sql GNUmakefile

# DO NOT DELETE

# [dbasync] the write engine from common/, built here with the SQL flags
async_db.o: ../common/async_db.c ../common/async_db.h ../common/showmsg.h $(wildcard ../../Makefile.cache)
	$(COMPILE.c) $(OUTPUT_OPTION) $<

# [loginread] the pool of reader threads, the same as the char-server's
char_async_load.o: ../char_sql/char_async_load.c ../char_sql/char_async_load.h ../common/showmsg.h $(wildcard ../../Makefile.cache)
	$(COMPILE.c) $(OUTPUT_OPTION) $<

login.o: login.c login.h ../char_sql/char_async_load.h $(COMMON_H)
