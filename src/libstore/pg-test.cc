#include "pg-store.hh"
#include "nix/util/error.hh"

#include <chrono>
#include <future>
#include <stdexcept>

namespace {

using nix::PgStore;
using Rows = std::vector<std::vector<std::optional<std::string>>>;
constexpr auto identity = "5b53131b-a81f-442c-b364-f619a493f9c0";
constexpr auto other = "5b53131b-a81f-442c-b364-f619a493f9c1";

void check(bool condition, const char * message)
{
    if (!condition)
        throw std::runtime_error(message);
}

template<typename Action>
void expectError(Action action)
{
    try {
        action();
    } catch (const nix::Error &) {
        return;
    }
    throw std::runtime_error("expected PostgreSQL store error");
}

void testIdentity(PgStore & db)
{
    expectError([] { PgStore missing("nix_test_missing", false); });
    expectError([&] { db.exec("VerifyStore", {identity}); });
    db.exec("Begin");
    db.exec("RegisterRealisedOutput", {"drv", "out", "/a", ""});
    expectError([&] { db.exec("ClaimStore", {identity}); });
    db.exec("Rollback");
    check(db.exec("ClaimStore", {identity}) == Rows{{identity}}, "initial claim");
    check(db.exec("ClaimStore", {identity}) == Rows{{identity}}, "retry claim");
    expectError([&] { db.exec("ClaimStore", {other}); });
    expectError([&] { db.exec("VerifyStore", {other}); });
    expectError([&] { db.exec("QueryPathInfo", {}); });
    expectError([&] { db.exec("QueryPathInfo", {std::string("a\0b", 3)}); });
}

void testTransactions(PgStore & db, PgStore & reader)
{
    reader.exec("VerifyStore", {identity});
    db.exec("Begin");
    auto path = db.exec("RegisterValidPath", {"/a", "hash", "4294967297", {}, {}, "1", "", {}});
    check(path == Rows{{"1"}}, "returned path ID");
    check(reader.exec("QueryPathInfo", {"/a"}).empty(), "uncommitted row visible");
    db.exec("Commit");
    check(
        reader.exec("QueryPathInfo", {"/a"}) == Rows{{"1", "hash", "4294967297", {}, {}, "1", "", {}}},
        "nullable columns and 64-bit timestamp");
    expectError([&] { reader.exec("InvalidatePath", {"/a"}); });

    db.exec("Begin");
    db.exec("UpdatePathInfo", {"123", "changed", {}, {}, {}, "/a"});
    expectError([&] { db.exec("AddReference", {"1", "999"}); });
    db.exec("Rollback");
    check(db.exec("QueryPathInfo", {"/a"}).at(0).at(1) == "hash", "rolled back update");

    db.exec("Begin");
    PgStore writer("nix_test", false);
    writer.exec("VerifyStore", {identity});
    std::promise<void> started;
    auto ready = started.get_future();
    auto next = std::async(std::launch::async, [&] {
        started.set_value();
        writer.exec("Begin");
        writer.exec("Commit");
    });
    ready.get();
    auto blocked = next.wait_for(std::chrono::milliseconds(100)) == std::future_status::timeout;
    db.exec("Rollback");
    next.get();
    check(blocked, "concurrent writer bypassed the transaction lock");
}

void testMetadata(PgStore & db)
{
    db.exec("Begin");
    auto id = db.exec("RegisterValidPath", {"/b", "second", "123", "/a", "789", {}, "sig", "ca"}).at(0).at(0);
    db.exec("AddReference", {"1", "1"});
    db.exec("AddReference", {id, "1"});
    db.exec("AddReference", {id, "1"});
    db.exec("AddDerivationOutput", {id, "out", "/a"});
    db.exec("AddDerivationOutput", {id, "out", "/c"});
    db.exec("RegisterRealisedOutput", {"drv", "out", "/c", "first"});
    db.exec("UpdateRealisedOutput", {"first second", "drv", "out"});
    db.exec("Commit");

    check(db.exec("QueryReferences", {id}) == Rows{{"/a"}}, "duplicate reference");
    check(db.exec("QueryReferrers", {"/a"}).size() == 2, "self reference and referrer");
    check(db.exec("QueryPathFromHashPart", {"/a0"}) == Rows{{"/b"}}, "ordered path lookup");
    check(db.exec("QueryValidPaths").size() == 2, "path enumeration");
    check(db.exec("QueryDerivationOutputs", {id}) == Rows{{"out", "/c"}}, "updated output");
    check(db.exec("QueryValidDerivers", {"/c"}) == Rows{{id, "/b"}}, "reverse output lookup");
    check(
        db.exec("QueryRealisedOutput", {"drv", "out"}).at(0).at(2) == "first second",
        "updated build trace signatures");
    db.exec("DeleteRealisedOutputByName", {"drv", "out"});
    check(db.exec("QueryRealisedOutput", {"drv", "out"}).empty(), "deleted build trace");

    expectError([&] { db.exec("InvalidatePath", {"/a"}); });
    db.exec("InvalidatePath", {"/b"});
    check(db.exec("QueryDerivationOutputs", {id}).empty(), "cascaded output deletion");
    db.exec("InvalidatePath", {"/a"});
    check(db.exec("QueryValidPaths").empty(), "self-reference cleanup");
    db.exec("Vacuum");
}

} // namespace

int main()
{
    PgStore db("nix_test", false);
    testIdentity(db);
    PgStore reader("nix_test", true);
    testTransactions(db, reader);
    testMetadata(db);

    db.exec("Begin");
    expectError([&] { db.exec("AddReference", {"1", "2"}); });
    expectError([&] { db.exec("Commit"); });
    expectError([&] { db.exec("QueryValidPaths"); });
}
