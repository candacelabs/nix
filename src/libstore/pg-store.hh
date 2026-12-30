#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct pg_conn;

namespace nix {

/** One libpq session, protected by the LocalStore state lock. */
class PgStore
{
    struct Close
    {
        void operator()(pg_conn * connection) const;
    };

    std::unique_ptr<pg_conn, Close> connection;
    bool transaction = false;

    using Row = std::vector<std::optional<std::string>>;
    using Rows = std::vector<Row>;

    Rows query(std::string_view operation, const Row & params);

public:
    PgStore(std::string service, bool readOnly);
    Rows exec(std::string_view operation, const Row & params = {});
};

} // namespace nix
