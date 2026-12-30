#pragma once

#include "nix/store/sqlite.hh"
#include "nix/util/util.hh"
#include "store-config-private.hh"

#if HAVE_POSTGRESQL
#  include "pg-store.hh"
#endif

#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace nix {

/* Only the local store's metadata uses this adapter. SQLite keeps its
   prepared statements and streaming cursors. PostgreSQL operation names
   refer to the generated queries, with SQL NULL preserved in both directions. */
struct LocalStoreDatabase
{
    using Params = std::vector<std::optional<std::string>>;
    using Rows = std::vector<Params>;

#if HAVE_POSTGRESQL
    std::unique_ptr<PgStore> postgres;
#endif

    bool isPostgres() const
    {
#if HAVE_POSTGRESQL
        return bool(postgres);
#else
        return false;
#endif
    }

    Rows exec([[maybe_unused]] std::string_view operation, [[maybe_unused]] const Params & params = {})
    {
#if HAVE_POSTGRESQL
        return postgres->exec(operation, params);
#else
        throw Error("PostgreSQL support is disabled");
#endif
    }

    class Transaction
    {
        std::optional<SQLiteTxn> sqlite;
        LocalStoreDatabase & db;
        bool active = true;

    public:
        Transaction(LocalStoreDatabase & db, SQLite & sqliteDb)
            : db(db)
        {
            if (db.isPostgres())
                db.exec("Begin");
            else
                sqlite.emplace(sqliteDb);
        }

        void commit()
        {
            if (sqlite)
                sqlite->commit();
            else
                db.exec("Commit");
            active = false;
        }

        ~Transaction()
        {
            if (active && !sqlite) {
                try {
                    db.exec("Rollback");
                } catch (...) {
                    ignoreExceptionInDestructor();
                }
            }
        }
    };

    struct Statement
    {
        LocalStoreDatabase & db;
        std::string_view operation;
        SQLiteStmt sqlite;

        Statement(LocalStoreDatabase & db, std::string_view operation)
            : db(db)
            , operation(operation)
        {
        }

        void create(SQLite & sqliteDb, const std::string & sql)
        {
            sqlite.create(sqliteDb, sql);
        }

        class Use
        {
            // Construct the SQLite cursor in place so that its destructor
            // resets the statement exactly once.
            struct Cursor
            {
                SQLiteStmt::Use use;

                explicit Cursor(SQLiteStmt & stmt)
                    : use(stmt.use())
                {
                }
            };

            Statement & stmt;
            std::optional<Cursor> sqlite;
            Params params;
            Rows rows;
            size_t position = 0;
            bool executed = false;

            const std::optional<std::string> & column(int col) const
            {
                return rows.at(position - 1).at(col);
            }

        public:
            explicit Use(Statement & stmt)
                : stmt(stmt)
            {
                if (!stmt.db.isPostgres())
                    sqlite.emplace(stmt.sqlite);
            }

            Use(const Use &) = delete;

            Use & apply(std::string_view value, bool notNull = true)
            {
                if (sqlite)
                    sqlite->use.apply(value, notNull);
                else if (notNull)
                    params.emplace_back(value);
                else
                    params.emplace_back(std::nullopt);
                return *this;
            }

            Use & apply(int64_t value, bool notNull = true)
            {
                if (sqlite)
                    sqlite->use.apply(value, notNull);
                else if (notNull)
                    params.emplace_back(std::to_string(value));
                else
                    params.emplace_back(std::nullopt);
                return *this;
            }

            void exec()
            {
                if (sqlite)
                    sqlite->use.exec();
                else
                    stmt.db.exec(stmt.operation, params);
            }

            bool next()
            {
                if (sqlite)
                    return sqlite->use.next();
                if (!executed) {
                    rows = stmt.db.exec(stmt.operation, params);
                    executed = true;
                }
                if (position == rows.size())
                    return false;
                ++position;
                return true;
            }

            bool isNull(int col)
            {
                return sqlite ? sqlite->use.isNull(col) : !column(col);
            }

            std::string getStr(int col)
            {
                if (sqlite)
                    return sqlite->use.getStr(col);
                if (!column(col))
                    throw Error("unexpected NULL in PostgreSQL store query '%s'", std::string(stmt.operation));
                return *column(col);
            }

            int64_t getInt(int col)
            {
                if (sqlite)
                    return sqlite->use.getInt(col);
                if (isNull(col))
                    return 0;
                auto result = string2Int<int64_t>(getStr(col));
                if (!result)
                    throw Error("invalid integer in PostgreSQL store query '%s'", std::string(stmt.operation));
                return *result;
            }

            uint64_t insertReturningId(SQLite & sqliteDb)
            {
                if (sqlite) {
                    exec();
                    return sqliteDb.getLastInsertedRowId();
                }
                if (!next() || isNull(0))
                    throw Error("PostgreSQL did not return the registered path ID");
                return getInt(0);
            }
        };

        Use use()
        {
            return Use(*this);
        }
    };
};

} // namespace nix
