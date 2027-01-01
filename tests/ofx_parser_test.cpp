// Tests of the OFX / QFX / QBO reader. All sample files contain invented data.
// Usage: ofx_parser_test <path to tests/data>

#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <wx/init.h>
#include "import_export/ofx_parser.h"

static int s_failed = 0;

#define CHECK(cond) do { if (!(cond)) { \
    std::printf("FAILED line %d: %s\n", __LINE__, #cond); s_failed++; } } while (0)

static bool same(double a, double b) { return std::fabs(a - b) < 1e-9; }

static bool parse(const std::string& s, std::vector<OFXStatement>& stmts)
{
    wxString error;
    const bool ok = OFXParser::parse(s.data(), s.size(), stmts, error);
    CHECK(ok == error.empty());
    return ok;
}

static std::string read(const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    std::stringstream buffer;
    buffer << file.rdbuf();
    CHECK(!buffer.str().empty());
    return buffer.str();
}

int main(int argc, char** argv)
{
    wxInitializer init;
    const std::string dir = argc > 1 ? argv[1] : "tests/data";
    std::vector<OFXStatement> s;
    double open = 0.0;

    // QBO, single line, two accounts, no institution name, Windows-1252
    CHECK(parse(read(dir + "/bank-two-accounts.qbo"), s));
    CHECK(s.size() == 2);
    if (s.size() == 2) {
        CHECK(s[0].kind == OFXStatement::BANK);
        CHECK(s[0].institution() == "RBC Royal Bank");
        CHECK(s[0].intu_bid == "00003");
        CHECK(s[0].type_label() == "Checking");
        CHECK(s[0].account_id == "01234-5551111");
        CHECK(s[0].account_suffix() == "1111");
        CHECK(s[0].currency == "CAD");
        CHECK(s[0].transactions.size() == 3);
        CHECK(s[0].transactions[0].name == wxString::FromUTF8("CAFÉ M&M"));
        CHECK(s[0].transactions[0].memo == "POS PURCHASE");
        CHECK(s[0].transactions[0].date == "2026-11-03");
        CHECK(same(s[0].transactions[0].amount, -45.10));
        CHECK(s[0].transactions[1].check_num == "117");
        CHECK(s[0].transactions[2].memo.empty());
        CHECK(!s[0].has_uncertain_sign());
        CHECK(s[0].opening_balance(open) && same(open, 1000.0));
        CHECK(s[0].first_date() == "2026-11-01");
        CHECK(s[1].type_label() == "Savings");
        CHECK(s[1].currency == "USD");
        CHECK(s[1].institution() == "RBC Royal Bank");
        CHECK(s[1].opening_balance(open) && same(open, 100.0));
    }

    // QFX, credit card, empty fields without end tags, missing FITID
    CHECK(parse(read(dir + "/credit-card.qfx"), s));
    CHECK(s.size() == 1);
    if (s.size() == 1) {
        CHECK(s[0].kind == OFXStatement::CREDIT_CARD);
        CHECK(s[0].institution() == "Example Card Co");
        CHECK(s[0].fid == "4321");
        CHECK(s[0].type_label() == "Credit Card");
        CHECK(OFXParser::normalize_account_id(s[0].account_id) == "4500000000009876");
        CHECK(s[0].transactions.size() == 4);
        CHECK(s[0].transactions[0].name.empty());
        CHECK(s[0].transactions[0].memo == "STREAMING SERVICE");
        CHECK(same(s[0].transactions[1].amount, -12.5));
        CHECK(s[0].transactions[1].name == "BAKERY & CO <1>");
        CHECK(s[0].transactions[1].orig_currency == "USD");
        CHECK(!s[0].transactions[2].fitid.empty());
        CHECK(s[0].transactions[2].fitid != s[0].transactions[3].fitid);
        CHECK(s[0].has_uncertain_sign() && same(s[0].signed_balance(), -142.49));
        CHECK(s[0].opening_balance(open) && same(open, -100.0));
    }

    // Credit card, the amount owed is positive
    CHECK(parse(read(dir + "/credit-card-positive.qbo"), s));
    CHECK(s.size() == 1);
    if (s.size() == 1) {
        CHECK(same(s[0].balance, 230.0));
        CHECK(s[0].balance_owed && same(s[0].signed_balance(), -230.0));
        CHECK(s[0].opening_balance(open) && same(open, -200.0));
        s[0].balance_owed = false; // the user says that the card has a credit
        CHECK(same(s[0].signed_balance(), 230.0));
        CHECK(s[0].opening_balance(open) && same(open, 260.0));
        s[0].balance = 0.0;
        CHECK(!s[0].has_uncertain_sign());
        CHECK(s[0].opening_balance(open) && same(open, 30.0));
    }

    // OFX 2.x (XML), CDATA, invalid transaction, no balance
    CHECK(parse(read(dir + "/xml-v2.ofx"), s));
    CHECK(s.size() == 1);
    if (s.size() == 1) {
        CHECK(s[0].institution() == "Example Bank");
        CHECK(s[0].type_label() == "Line of Credit");
        CHECK(s[0].transactions.size() == 2);
        CHECK(s[0].transactions[0].name == wxString::FromUTF8("Été"));
        CHECK(s[0].transactions[0].memo == "a & b < c");
        CHECK(!s[0].transactions[1].amount_ok);
        CHECK(s[0].transactions[1].date.empty());
        CHECK(!s[0].opening_balance(open));
    }

    // Investment: cash transactions are read, trades are counted
    CHECK(parse(
        "<OFX><INVSTMTMSGSRSV1><INVSTMTTRNRS><INVSTMTRS><CURDEF>USD"
        "<INVACCTFROM><BROKERID>b.com<ACCTID>9</INVACCTFROM><INVTRANLIST><DTSTART>20260101<DTEND>20260131"
        "<BUYSTOCK><INVBUY><UNITS>1</INVBUY></BUYSTOCK>"
        "<INVBANKTRAN><STMTTRN><DTPOSTED>20260102<TRNAMT>5<FITID>1</STMTTRN><SUBACCTFUND>CASH</INVBANKTRAN>"
        "</INVTRANLIST></INVSTMTRS></INVSTMTTRNRS></INVSTMTMSGSRSV1></OFX>", s));
    CHECK(s.size() == 1 && s[0].transactions.size() == 1 && s[0].unsupported_count == 1);

    // A US routing number is not a Canadian institution
    OFXStatement us;
    us.currency = "CAD"; us.bank_id = "061400002";
    CHECK(us.institution().empty());
    us.bank_id = "0004"; us.currency = "USD";
    CHECK(us.institution().empty());

    // Unusable and truncated files
    CHECK(!parse("", s));
    CHECK(!parse("Date,Amount\n2026-01-01,5", s));
    CHECK(!parse("<OFX>", s));
    CHECK(!parse("<OFX></OFX>", s));
    const std::string sample = read(dir + "/bank-two-accounts.qbo");
    for (size_t n = 0; n < sample.size(); ++n)
        parse(sample.substr(0, n), s); // must not crash

    double v = 0.0;
    CHECK(OFXParser::parse_amount("+1,234.56", v) && same(v, 1234.56));
    CHECK(OFXParser::parse_amount("1.234,56", v) && same(v, 1234.56));
    CHECK(!OFXParser::parse_amount("nan", v));
    CHECK(!OFXParser::parse_amount("", v));
    CHECK(OFXParser::parse_date("20240229") == "2024-02-29");
    CHECK(OFXParser::parse_date("20230229").empty());

    std::printf(s_failed ? "%d checks failed\n" : "all checks passed\n", s_failed);
    return s_failed ? 1 : 0;
}
