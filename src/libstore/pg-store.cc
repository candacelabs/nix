#include "pg-store.hh"
#include "pg-queries.hh"
#include "nix/util/error.hh"

#include <libpq-fe.h>

#include <algorithm>

namespace nix {

void PgStore::Close::operator()(pg_conn * connection) const
{
    PQfinish(connection);
}

PgStore::PgStore(std::string service, bool readOnly)
{
    if (service.empty() || service.find('\0') != std::string::npos)
        throw Error("invalid PostgreSQL service name");

    const char * keys[] = {"service", nullptr};
    const char * values[] = {service.c_str(), nullptr};
    connection.reset(PQconnectdbParams(keys, values, 0));
    if (!connection || PQstatus(connection.get()) != CONNECTION_OK)
        throw Error("cannot connect to PostgreSQL store service '%s'", service);

    if (readOnly)
        query("ReadOnly", {});
}

PgStore::Rows PgStore::query(std::string_view operation, const Row & params)
{
    auto statement = std::ranges::find(pgQueries, operation, &PgQuery::name);
    if (statement == std::end(pgQueries) || statement->parameters != params.size())
        throw Error("invalid PostgreSQL store operation '%s'", std::string(operation));

    std::vector<const char *> values;
    for (auto & value : params) {
        if (value && value->find('\0') != std::string::npos)
            throw Error("NUL byte in PostgreSQL store parameter");
        values.push_back(value ? value->c_str() : nullptr);
    }

    std::unique_ptr<PGresult, decltype(&PQclear)> result(
        PQexecParams(connection.get(), statement->sql, values.size(), nullptr, values.data(), nullptr, nullptr, 0),
        &PQclear);
    if (!result
        || (PQresultStatus(result.get()) != PGRES_COMMAND_OK && PQresultStatus(result.get()) != PGRES_TUPLES_OK)) {
        auto state = result ? PQresultErrorField(result.get(), PG_DIAG_SQLSTATE) : nullptr;
        throw Error(
            "PostgreSQL store operation '%s' failed (%s)", std::string(operation), state ? state : "connection error");
    }
    if (operation == "Commit" && std::string_view(PQcmdStatus(result.get())) != "COMMIT")
        throw Error("PostgreSQL store transaction was rolled back");

    Rows rows;
    for (int i = 0; i < PQntuples(result.get()); ++i) {
        auto & row = rows.emplace_back();
        for (int j = 0; j < PQnfields(result.get()); ++j) {
            if (PQgetisnull(result.get(), i, j))
                row.emplace_back(std::nullopt);
            else
                row.emplace_back(std::in_place, PQgetvalue(result.get(), i, j), PQgetlength(result.get(), i, j));
        }
    }
    return rows;
}

PgStore::Rows PgStore::exec(std::string_view operation, const Row & params)
{
    if (!connection)
        throw Error("PostgreSQL store connection is unusable");
    if (operation == "Begin" && transaction)
        throw Error("nested PostgreSQL store transaction");
    if ((operation == "Commit" || operation == "Rollback") && !transaction)
        throw Error("no PostgreSQL store transaction");

    try {
        auto rows = query(operation, params);
        if (operation == "Begin") {
            transaction = true;
            // The local state lock only protects this process. Serialize writers across sessions.
            if (query("LockStore", {}).empty())
                throw Error("missing PostgreSQL store identity");
        } else if (operation == "Commit" || operation == "Rollback")
            transaction = false;
        else if ((operation == "ClaimStore" || operation == "VerifyStore") && rows.empty())
            throw Error("PostgreSQL store identity mismatch or unclaimed database contains data");
        return rows;
    } catch (...) {
        if (operation == "Rollback" || operation == "Commit" || PQstatus(connection.get()) != CONNECTION_OK)
            connection.reset();
        else if (operation == "Begin" && transaction) {
            try {
                exec("Rollback");
            } catch (...) {
                connection.reset();
            }
        }
        throw;
    }
}

} // namespace nix
