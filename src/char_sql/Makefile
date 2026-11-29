# [build] Link target = the real output file (a target named `char-server_sql` writing
# ../../char-server_sql never existed, so the server was relinked on every `make`).
all sql: ../../char-server_sql

COMMON_OBJ = ../common/obj/core.o ../common/obj/socket.o ../common/obj/send_worker.o ../common/obj/rxthread.o ../common/obj/timer.o \
	../common/obj/db.o ../common/obj/plugins.o ../common/obj/lock.o \
	../common/obj/malloc.o ../common/obj/showmsg.o ../common/obj/utils.o \
	../common/obj/strlib.o ../common/obj/grfio.o \
	../common/obj/mapindex.o ../common/obj/ers.o ../common/obj/attacklog.o
COMMON_H = ../common/core.h ../common/socket.h ../common/timer.h ../common/mmo.h \
	../common/version.h ../common/db.h ../common/plugins.h ../common/lock.h \
	../common/malloc.h ../common/showmsg.h ../common/utils.h ../common/strlib.h \
	../common/grfio.h ../common/mapindex.h

# [build] Rebuild on ANY char or common header change (see src/map/Makefile): the dep lines below are
# hand-kept and incomplete (char.o does not list socket.h/mmo.h), so a struct change would leave
# objects compiled against the old layout. ../../Makefile.cache holds the compiler flags (flag change ->
# rebuild).
CHAR_ALL_H = $(wildcard *.h) $(wildcard ../common/*.h) $(wildcard ../../Makefile.cache)

%.o: %.c $(CHAR_ALL_H)
	$(COMPILE.c) $(OUTPUT_OPTION) $<

../../char-server_sql: char.o char_async_load.o inter.o int_party.o int_guild.o int_storage.o int_pet.o int_homun.o int_quest.o int_achievement.o int_mercenary.o itemdb.o async_db.o $(COMMON_OBJ)
	$(CC) -o $@ $^ $(LIB_S)

clean:
	rm -f *.o ../../char-server_sql GNUmakefile

# DO NOT DELETE

# [dbasync] the write engine from common/, built here with the SQL flags
async_db.o: ../common/async_db.c ../common/async_db.h ../common/showmsg.h $(wildcard ../../Makefile.cache)
	$(COMPILE.c) $(OUTPUT_OPTION) $<

char.o: char.c char.h char_async_load.h ../common/strlib.h itemdb.h ../common/showmsg.h
char_async_load.o: char_async_load.c char_async_load.h ../common/showmsg.h
inter.o: inter.c inter.h int_party.h int_guild.h int_storage.h int_pet.h int_homun.h ../common/mmo.h char.h ../common/socket.h ../common/showmsg.h
int_party.o: int_party.c int_party.h inter.h ../common/mmo.h char.h ../common/socket.h ../common/timer.h ../common/db.h ../common/showmsg.h
int_guild.o: int_guild.c int_guild.h inter.h ../common/mmo.h char.h ../common/socket.h ../common/db.h ../common/showmsg.h
int_storage.o: int_storage.c int_storage.h char.h itemdb.h ../common/showmsg.h
int_pet.o: int_pet.c int_pet.h inter.h char.h ../common/mmo.h ../common/socket.h ../common/db.h ../common/showmsg.h
int_homun.o: int_homun.c int_homun.h inter.h char.h ../common/mmo.h ../common/socket.h ../common/db.h ../common/showmsg.h
int_quest.o: int_quest.c int_quest.h inter.h char.h ../common/mmo.h ../common/socket.h ../common/db.h ../common/showmsg.h
int_achievement.o: int_achievement.c int_achievement.h inter.h char.h ../common/mmo.h ../common/socket.h ../common/db.h ../common/showmsg.h
int_mercenary.o: int_mercenary.c int_mercenary.h inter.h char.h ../common/mmo.h ../common/socket.h ../common/db.h ../common/showmsg.h
itemdb.o: itemdb.c itemdb.h ../common/db.h ../common/mmo.h ../common/showmsg.h
