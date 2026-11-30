-- [slowlog] loginlog by account name (S. 2026-11-30, his slow.log of 22-30.11). The web site asks
--   select `time`,`ip`,`user`,`rcode` from `loginlog` where `user` in (...) order by `time` desc limit 5
-- and loginlog has an index on `ip` only, so every such query read the whole table (555 000 rows on 30.11) while
-- holding the MyISAM table lock -- the game's own loginlog INSERTs waited behind it (up to 12 s in the log).
-- This index makes it a short range read. Run by hand once:
--   mysql ragnarok < sql-files/upgrade_2026-11-30_loginlog_user_index.sql
-- "Duplicate key name" = the index is there already -- harmless.
ALTER TABLE `loginlog` ADD INDEX `user_time` (`user`, `time`);
-- For the newest logins of MANY accounts at once (the site passes ~200 farm logins): with an index on `time` alone
-- the site's query can walk back from the newest rows -- select ... from `loginlog` FORCE INDEX (`time`) where
-- `user` in (...) order by `time` desc limit 5 -- instead of reading every row of every listed account and sorting.
ALTER TABLE `loginlog` ADD INDEX `time` (`time`);
