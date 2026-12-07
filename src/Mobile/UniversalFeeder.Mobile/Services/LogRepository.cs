using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Threading.Tasks;
using Microsoft.Maui.Storage;
using SQLite;
using UniversalFeeder.Mobile.Models;

namespace UniversalFeeder.Mobile.Services
{
    public class LogRepository
    {
        readonly SQLiteAsyncConnection _db;
        readonly SemaphoreSlim _gate = new(1, 1);
        bool _ready;

        public LogRepository()
        {
            var dbPath = Path.Combine(FileSystem.AppDataDirectory, "universalfeeder.db3");
            _db = new SQLiteAsyncConnection(dbPath);
        }

        async Task EnsureReadyAsync()
        {
            if (_ready) return;
            await _gate.WaitAsync();
            try
            {
                if (!_ready)
                {
                    await _db.CreateTableAsync<FeedingLogDb>();
                    _ready = true;
                }
            }
            finally
            {
                _gate.Release();
            }
        }

        public async Task<int> InsertLogAsync(FeedingLogDb log)
        {
            await EnsureReadyAsync();
            return await _db.InsertAsync(log);
        }

        public async Task<List<FeedingLogDb>> GetLogsForFeederAsync(string feederId, int limit = 100)
        {
            await EnsureReadyAsync();
            if (string.IsNullOrWhiteSpace(feederId)) return new List<FeedingLogDb>();
            var q = await _db.Table<FeedingLogDb>()
                .Where(x => x.FeederId == feederId)
                .OrderByDescending(x => x.TimestampUtc)
                .Take(limit)
                .ToListAsync();
            return q.OrderBy(x => x.TimestampUtc).ToList();
        }

        public async Task<int> DeleteOldLogsAsync(DateTime olderThan)
        {
            await EnsureReadyAsync();
            return await _db.ExecuteAsync("DELETE FROM FeedingLogDb WHERE TimestampUtc < ?", olderThan);
        }
    }
}
