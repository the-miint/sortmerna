/*
@copyright 2016-2026 Clarity Genomics Inc
@copyright 2012-2016 Bonsai Bioinformatics Research Group
@copyright 2014-2016 Knight Lab, Department of Pediatrics, UCSD, La Jolla

@parblock
SortMeRNA - next-generation reads filter for metatranscriptomic or total RNA

This is a free software: you can redistribute it and/or modify
it under the terms of the GNU Lesser General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

SortMeRNA is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
GNU Lesser General Public License for more details.

You should have received a copy of the GNU Lesser General Public License
along with SortMeRNA. If not, see <http://www.gnu.org/licenses/>.
@endparblock

@contributors Jenya Kopylova   jenya.kopylov@gmail.com
              Laurent Noé      laurent.noe@lifl.fr
              Pierre Pericard  pierre.pericard@lifl.fr
              Daniel McDonald  wasade@gmail.com
              Mikaël Salson    mikael.salson@lifl.fr
              Hélène Touzet    helene.touzet@lifl.fr
              Rob Knight       robknight@ucsd.edu
*/

/*
 * FILE: kvdb.cpp
 * Created: Jun 05, 2018
 */
#include "kvdb.hpp"
#include "common.hpp"

#include <iostream>
#include <filesystem>
#include <memory>

#include "rocksdb/write_batch.h"
#include "rocksdb/iterator.h"

namespace sortmerna {

KeyValueDatabase::KeyValueDatabase(std::string const &kvdbPath)
{
	// init and open key-value database for read matches
	options.IncreaseParallelism();
	options.compression = rocksdb::kZlibCompression;
	options.create_if_missing = true;
	rocksdb::Status s = rocksdb::DB::Open(options, kvdbPath, &kvdb);
	if (!s.ok())
		SMR_THROW("Failed to open key-value database at ", kvdbPath, ": ", s.ToString());
}

KeyValueDatabase::KeyValueDatabase() {}

/*
 * Remove database files from the given location
 */
int KeyValueDatabase::clear(std::string dbpath)
{
	return 0;
} // ~KeyValueDatabase::clear

void KeyValueDatabase::put(std::string key, std::string val)
{
	if (!kvdb) {
		std::lock_guard<std::mutex> lk(mem_mutex);
		mem[std::move(key)] = std::move(val);
		return;
	}
	rocksdb::Status s = kvdb->Put(rocksdb::WriteOptions(), key, val);
}

std::string KeyValueDatabase::get(std::string key)
{
	if (!kvdb) {
		std::lock_guard<std::mutex> lk(mem_mutex);
		auto it = mem.find(key);
		return it == mem.end() ? std::string() : it->second;
	}
	std::string val;
	rocksdb::Status s = kvdb->Get(rocksdb::ReadOptions(), key, &val);
	return val;
}

bool KeyValueDatabase::has(const std::string& key)
{
	if (!kvdb) {
		std::lock_guard<std::mutex> lk(mem_mutex);
		return mem.count(key) > 0;
	}
	std::string val;
	rocksdb::Status s = kvdb->Get(rocksdb::ReadOptions(), key, &val);
	return s.ok();
}

void KeyValueDatabase::del(const std::string& key)
{
	if (!kvdb) {
		std::lock_guard<std::mutex> lk(mem_mutex);
		mem.erase(key);
		return;
	}
	kvdb->Delete(rocksdb::WriteOptions(), key);
}

void KeyValueDatabase::put_batch(const std::vector<std::pair<std::string, std::string>>& kvs)
{
	if (!kvdb) {
		std::lock_guard<std::mutex> lk(mem_mutex);
		for (const auto& kv : kvs)
			mem[kv.first] = kv.second;
		return;
	}
	rocksdb::WriteBatch batch;
	for (const auto& kv : kvs) {
		batch.Put(kv.first, kv.second);
	}
	kvdb->Write(rocksdb::WriteOptions(), &batch);
}

void KeyValueDatabase::iter_prefix(const std::string& prefix,
                                   const std::function<bool(const std::string&, const std::string&)>& fn)
{
	if (!kvdb) {
		// Copied out so fn runs unlocked and may write to this database.
		std::vector<std::pair<std::string, std::string>> hits;
		{
			std::lock_guard<std::mutex> lk(mem_mutex);
			for (auto it = mem.lower_bound(prefix);
			     it != mem.end() && it->first.compare(0, prefix.size(), prefix) == 0; ++it)
				hits.push_back(*it);
		}
		for (const auto& kv : hits)
			if (!fn(kv.first, kv.second))
				break;
		return;
	}
	std::unique_ptr<rocksdb::Iterator> it(kvdb->NewIterator(rocksdb::ReadOptions()));
	for (it->Seek(prefix); it->Valid(); it->Next()) {
		auto key = it->key();
		if (key.size() < prefix.size() || std::memcmp(key.data(), prefix.data(), prefix.size()) != 0)
			break;
		std::string k(key.data(), key.size());
		auto val = it->value();
		std::string v(val.data(), val.size());
		if (!fn(k, v))
			break;
	}
}

void KeyValueDatabase::delete_prefix(const std::string& prefix)
{
	if (!kvdb) {
		std::lock_guard<std::mutex> lk(mem_mutex);
		auto it = mem.lower_bound(prefix);
		while (it != mem.end() && it->first.compare(0, prefix.size(), prefix) == 0)
			it = mem.erase(it);
		return;
	}
	std::unique_ptr<rocksdb::Iterator> it(kvdb->NewIterator(rocksdb::ReadOptions()));
	rocksdb::WriteBatch batch;
	for (it->Seek(prefix); it->Valid(); it->Next()) {
		auto key = it->key();
		if (key.size() < prefix.size() || std::memcmp(key.data(), prefix.data(), prefix.size()) != 0)
			break;
		batch.Delete(key);
	}
	kvdb->Write(rocksdb::WriteOptions(), &batch);
}

void KeyValueDatabase::flush_wal()
{
	if (!kvdb)
		return;
	// Sync the WAL only; we don't need a memtable flush here. After this call,
	// every Put issued earlier from any thread is durable on disk.
	kvdb->FlushWAL(/*sync=*/true);
}
} // namespace sortmerna
