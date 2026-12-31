/*******************************************************
 OFX / QFX / QBO file reader for Money Manager Ex

 This program is free software; you can redistribute it and/or modify
 it under the terms of the GNU General Public License as published by
 the Free Software Foundation; either version 2 of the License, or
 (at your option) any later version.

 This program is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 GNU General Public License for more details.

 You should have received a copy of the GNU General Public License
 along with this program; if not, write to the Free Software
 Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 ********************************************************/

#include "ofx_parser.h"

#include <cmath>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <wx/datetime.h>
#include <wx/strconv.h>
#include <wx/translation.h>

namespace
{

struct Node
{
    std::string name;
    std::string text;
    std::vector<std::unique_ptr<Node>> children;

    const Node* child(const char* child_name) const
    {
        for (const auto& c : children) {
            if (c->name == child_name)
                return c.get();
        }
        return nullptr;
    }

    void find_all(const char* node_name, std::vector<const Node*>& found) const
    {
        for (const auto& c : children) {
            if (c->name == node_name)
                found.push_back(c.get());
            else
                c->find_all(node_name, found);
        }
    }
};

// Fields which some institutions leave empty and without an end tag.
// They must not be mistaken for the start of an aggregate.
bool is_field(const std::string& name)
{
    static const std::set<std::string> fields = {
        "ACCTID", "ACCTKEY", "ACCTTYPE", "BALAMT", "BANKID", "BRANCHID",
        "CHECKNUM", "CODE", "CURDEF", "CURRATE", "CURSYM", "DTASOF", "DTAVAIL",
        "DTEND", "DTPOSTED", "DTSERVER", "DTSTART", "DTUSER", "FID", "FITID",
        "INTU.BID", "INTU.USERID", "LANGUAGE", "MEMO", "MESSAGE", "NAME", "ORG",
        "PAYEEID", "REFNUM", "SEVERITY", "SIC", "SRVRTID", "TRNAMT", "TRNTYPE",
        "TRNUID"
    };
    return fields.count(name) > 0;
}

std::string trim(const std::string& s)
{
    const char* ws = " \t\r\n";
    const size_t first = s.find_first_not_of(ws);
    if (first == std::string::npos)
        return "";
    return s.substr(first, s.find_last_not_of(ws) - first + 1);
}

std::string upper(std::string s)
{
    for (char& c : s) {
        if (c >= 'a' && c <= 'z')
            c = static_cast<char>(c - 'a' + 'A');
    }
    return s;
}

bool is_letter(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

// A '<' starts a tag only if a tag name follows, e.g., not in "A < B".
bool is_tag_start(const std::string& s, size_t pos)
{
    if (pos + 1 >= s.size())
        return false;
    const char c = s[pos + 1];
    return is_letter(c) || (c == '/' && pos + 2 < s.size() && is_letter(s[pos + 2]));
}

std::unique_ptr<Node> build_tree(const std::string& s, size_t pos)
{
    auto root = std::make_unique<Node>();
    std::vector<Node*> stack = { root.get() };

    while (pos < s.size()) {
        if (s.compare(pos, 4, "<!--") == 0) {
            const size_t end = s.find("-->", pos);
            if (end == std::string::npos)
                break;
            pos = end + 3;
            continue;
        }
        if (s[pos] != '<' || !is_tag_start(s, pos)) {
            ++pos;
            continue;
        }

        const size_t end = s.find('>', pos);
        if (end == std::string::npos)
            break;
        const bool closing = s[pos + 1] == '/';
        const size_t name_pos = pos + (closing ? 2 : 1);
        std::string name = s.substr(name_pos, end - name_pos);
        const bool self_closed = !name.empty() && name.back() == '/';
        name = upper(name.substr(0, name.find_first_of(" \t\r\n/")));
        pos = end + 1;

        if (closing) {
            // Close also any unclosed children; ignore an unmatched end tag.
            for (size_t i = stack.size() - 1; i > 0; --i) {
                if (stack[i]->name == name) {
                    stack.resize(i);
                    break;
                }
            }
            continue;
        }

        auto node = std::make_unique<Node>();
        node->name = name;
        Node* node_p = node.get();
        stack.back()->children.push_back(std::move(node));
        if (self_closed)
            continue;

        std::string text;
        while (pos < s.size()) {
            if (s.compare(pos, 9, "<![CDATA[") == 0) {
                const size_t cdata_end = s.find("]]>", pos);
                if (cdata_end == std::string::npos) {
                    pos = s.size();
                    break;
                }
                // Protect the content from entity decoding.
                for (size_t i = pos + 9; i < cdata_end; ++i) {
                    if (s[i] == '&')
                        text += "&amp;";
                    else
                        text += s[i];
                }
                pos = cdata_end + 3;
            }
            else if (s.compare(pos, 4, "<!--") == 0 || (s[pos] == '<' && is_tag_start(s, pos)))
                break;
            else
                text += s[pos++];
        }
        node_p->text = trim(text);

        if (!node_p->text.empty() || is_field(name)) {
            // Skip the optional end tag of a field.
            const std::string end_tag = "</" + name;
            if (upper(s.substr(pos, end_tag.size())) == end_tag) {
                const size_t tag_end = s.find('>', pos);
                pos = tag_end == std::string::npos ? s.size() : tag_end + 1;
            }
        }
        else
            stack.push_back(node_p);
    }

    return root;
}

wxString decode_entities(const wxString& text)
{
    if (text.Find('&') == wxNOT_FOUND)
        return text;

    static const std::map<wxString, wxString> entities = {
        { "amp", "&" }, { "lt", "<" }, { "gt", ">" },
        { "quot", "\"" }, { "apos", "'" }, { "nbsp", " " }
    };

    wxString result;
    size_t pos = 0;
    while (pos < text.length()) {
        const size_t end = text[pos] == '&' ? text.find(';', pos) : wxString::npos;
        if (end != wxString::npos && end - pos <= 9) {
            const wxString name = text.substr(pos + 1, end - pos - 1);
            const auto it = entities.find(name.Lower());
            unsigned long code = 0;
            if (it != entities.end()) {
                result += it->second;
                pos = end + 1;
                continue;
            }
            const bool is_number = name.StartsWith("#x") || name.StartsWith("#X")
                ? name.Mid(2).ToULong(&code, 16)
                : name.StartsWith("#") && name.Mid(1).ToULong(&code, 10);
            if (is_number && code >= 32 && code <= 0xFFFF && (code < 0xD800 || code > 0xDFFF)) {
                result += wxUniChar(static_cast<unsigned int>(code));
                pos = end + 1;
                continue;
            }
        }
        result += text[pos++];
    }
    return result;
}

wxString decode(const std::string& text)
{
    // Files often declare a wrong character set, hence detect UTF-8 from the content.
    wxString result = wxString::FromUTF8(text.data(), text.size());
    if (result.empty() && !text.empty())
        result = wxString(text.data(), wxCSConv(wxFONTENCODING_CP1252), text.size());
    if (result.empty() && !text.empty())
        result = wxString(text.data(), wxConvISO8859_1, text.size());

    result = decode_entities(result);
    result.Replace("\r", " ");
    result.Replace("\n", " ");
    result.Replace("\t", " ");
    while (result.Replace("  ", " ") > 0) {}
    return result.Trim(true).Trim(false);
}

wxString field(const Node* parent, const char* name)
{
    const Node* node = parent ? parent->child(name) : nullptr;
    return node ? decode(node->text) : wxString();
}

OFXTransaction read_transaction(const Node* node)
{
    OFXTransaction trx;
    trx.fitid       = field(node, "FITID");
    trx.type        = field(node, "TRNTYPE").Upper();
    trx.date        = OFXParser::parse_date(field(node, "DTPOSTED"));
    trx.amount_text = field(node, "TRNAMT");
    trx.amount_ok   = OFXParser::parse_amount(trx.amount_text, trx.amount);
    trx.name        = field(node, "NAME");
    trx.memo        = field(node, "MEMO");
    trx.check_num   = field(node, "CHECKNUM");
    if (trx.name.empty())
        trx.name = field(node->child("PAYEE"), "NAME");
    if (const Node* currency = node->child("ORIGCURRENCY"))
        trx.orig_currency = field(currency, "CURSYM").Upper();
    else if (const Node* currency2 = node->child("CURRENCY"))
        trx.orig_currency = field(currency2, "CURSYM").Upper();
    return trx;
}

void read_statement(const Node* node, OFXStatement::KIND kind, OFXStatement& stmt)
{
    static const char* account_tags[] = { "BANKACCTFROM", "CCACCTFROM", "INVACCTFROM" };

    stmt.kind     = kind;
    stmt.currency = field(node, "CURDEF").Upper();

    const Node* account = node->child(account_tags[kind]);
    stmt.account_id   = field(account, "ACCTID");
    stmt.account_type = field(account, "ACCTTYPE").Upper();
    stmt.bank_id      = field(account, kind == OFXStatement::INVESTMENT ? "BROKERID" : "BANKID");
    stmt.branch_id    = field(account, "BRANCHID");

    if (const Node* balance = node->child("LEDGERBAL")) {
        stmt.has_balance  = OFXParser::parse_amount(field(balance, "BALAMT"), stmt.balance);
        stmt.balance_date = OFXParser::parse_date(field(balance, "DTASOF"));
        // Some institutions report the amount owed on a card as a negative number,
        // others (e.g., RBC) as a positive one. A card rarely has a credit.
        stmt.balance_owed = stmt.has_uncertain_sign();
    }

    const bool is_investment = kind == OFXStatement::INVESTMENT;
    const Node* list = node->child(is_investment ? "INVTRANLIST" : "BANKTRANLIST");
    if (!list)
        return;

    stmt.start_date = OFXParser::parse_date(field(list, "DTSTART"));
    stmt.end_date   = OFXParser::parse_date(field(list, "DTEND"));

    if (is_investment) {
        for (const auto& child : list->children) {
            if (child->text.empty() && child->name != "INVBANKTRAN" && !is_field(child->name))
                stmt.unsupported_count++;
        }
    }

    std::vector<const Node*> trx_nodes;
    list->find_all("STMTTRN", trx_nodes);
    std::map<wxString, int> missing_ids;
    for (const Node* trx_node : trx_nodes) {
        OFXTransaction trx = read_transaction(trx_node);
        if (trx.fitid.empty()) {
            // Repeatable, so that a second import of the same file finds duplicates.
            const wxString key = "NOID-" + trx.date + "-" + trx.amount_text + "-" + trx.name.Left(20);
            trx.fitid = wxString::Format("%s-%d", key, ++missing_ids[key]);
        }
        stmt.transactions.push_back(trx);
    }
}

// Canadian files usually omit the name of the institution, but contain its number.
wxString canadian_institution(const wxString& bank_id, const wxString& currency)
{
    static const std::map<wxString, wxString> institutions = {
        { "001", "BMO Bank of Montreal" },
        { "002", "Scotiabank" },
        { "003", "RBC Royal Bank" },
        { "004", "TD Canada Trust" },
        { "006", "National Bank of Canada" },
        { "010", "CIBC" },
        { "016", "HSBC Bank Canada" },
        { "030", "Canadian Western Bank" },
        { "039", "Laurentian Bank" },
        { "219", "ATB Financial" },
        { "614", "Tangerine" },
        { "815", "Desjardins" }
    };

    if (bank_id.empty() || bank_id.find_first_not_of("0123456789") != wxString::npos)
        return "";

    wxString number;
    if (bank_id.length() == 9 && bank_id.StartsWith("00") && (currency == "CAD" || currency == "USD"))
        // 0 + institution + transit. A leading "00" is never a US routing number.
        number = bank_id.Mid(1, 3);
    else if (currency != "CAD")
        return "";
    else if (bank_id.length() == 3)
        number = bank_id;
    else if (bank_id.length() == 4 && bank_id[0] == '0')
        number = bank_id.Mid(1);

    const auto it = institutions.find(number);
    return it == institutions.end() ? wxString() : it->second;
}

} // namespace

//----------------------------------------------------------------------------

wxString OFXStatement::institution() const
{
    // Some files have a number or a placeholder instead of a name.
    if (org.find_first_not_of("0123456789 -") != wxString::npos && org.length() > 1)
        return org;
    return canadian_institution(bank_id, currency);
}

wxString OFXStatement::type_label() const
{
    if (kind == CREDIT_CARD)          return wxTRANSLATE("Credit Card");
    if (kind == INVESTMENT)           return wxTRANSLATE("Investment");
    if (account_type == "SAVINGS")    return wxTRANSLATE("Savings");
    if (account_type == "MONEYMRKT")  return wxTRANSLATE("Money Market");
    if (account_type == "CREDITLINE") return wxTRANSLATE("Line of Credit");
    if (account_type == "CD")         return wxTRANSLATE("Term Deposit");
    return wxTRANSLATE("Checking");
}

wxString OFXStatement::account_suffix() const
{
    return OFXParser::normalize_account_id(account_id).Right(4);
}

bool OFXStatement::has_uncertain_sign() const
{
    return kind == CREDIT_CARD && has_balance && balance != 0.0;
}

double OFXStatement::signed_balance() const
{
    if (!has_uncertain_sign())
        return balance;
    return balance_owed ? -std::fabs(balance) : std::fabs(balance);
}

bool OFXStatement::opening_balance(double& value) const
{
    if (!has_balance)
        return false;

    double sum = 0.0;
    for (const auto& trx : transactions) {
        if (!trx.amount_ok || trx.date.empty())
            continue;
        if (balance_date.empty() || trx.date <= balance_date)
            sum += trx.amount;
    }
    // Avoid binary noise, e.g., 0.30000000000000004
    value = std::round((signed_balance() - sum) * 10000.0) / 10000.0;
    return true;
}

wxString OFXStatement::first_date() const
{
    wxString first = start_date;
    for (const auto& trx : transactions) {
        if (!trx.date.empty() && (first.empty() || trx.date < first))
            first = trx.date;
    }
    return first;
}

//----------------------------------------------------------------------------

wxString OFXParser::normalize_account_id(const wxString& account_id)
{
    wxString result;
    for (const wxUniChar c : account_id) {
        if (c != ' ' && c != '-')
            result += c;
    }
    return result.Upper();
}

bool OFXParser::parse_amount(const wxString& text, double& value)
{
    wxString s = text;
    s.Replace(" ", "");
    if (s.StartsWith("+"))
        s = s.Mid(1);

    // OFX has no thousands separator and allows both '.' and ',' as the decimal
    // separator. If a file has both, then the last one is the decimal separator.
    const int comma = s.Find(',', true);
    const int point = s.Find('.', true);
    if (comma != wxNOT_FOUND && point != wxNOT_FOUND)
        s.Replace(comma > point ? "." : ",", "");
    s.Replace(",", ".");

    // Accept only plain numbers (ToCDouble accepts also "nan", "inf", and "0x1").
    if (s.empty() || s.find_first_not_of("0123456789.-") != wxString::npos)
        return false;
    double number = 0.0;
    if (!s.ToCDouble(&number))
        return false;
    value = number;
    return true;
}

wxString OFXParser::parse_date(const wxString& text)
{
    const wxString s = text.Left(8);
    if (s.length() != 8 || s.find_first_not_of("0123456789") != wxString::npos)
        return "";
    long year, month, day;
    s.Mid(0, 4).ToLong(&year);
    s.Mid(4, 2).ToLong(&month);
    s.Mid(6, 2).ToLong(&day);
    if (year < 1900 || month < 1 || month > 12 || day < 1 ||
        day > wxDateTime::GetNumberOfDays(static_cast<wxDateTime::Month>(month - 1), year)
    )
        return "";
    return wxString::Format("%04ld-%02ld-%02ld", year, month, day);
}

bool OFXParser::parse(const char* data, size_t length,
    std::vector<OFXStatement>& statements, wxString& error
) {
    statements.clear();
    error.clear();

    const std::string content(data, length);
    const size_t start = upper(content).find("<OFX>");
    if (start == std::string::npos) {
        error = _("This is not an OFX, QFX or QBO file: the <OFX> tag is missing.");
        return false;
    }

    const auto root = build_tree(content, start);
    const Node* ofx = root->child("OFX");

    wxString org, fid, intu_bid;
    if (const Node* signon = ofx->child("SIGNONMSGSRSV1")) {
        if (const Node* sonrs = signon->child("SONRS")) {
            org      = field(sonrs->child("FI"), "ORG");
            fid      = field(sonrs->child("FI"), "FID");
            intu_bid = field(sonrs, "INTU.BID");
        }
    }

    static const char* statement_tags[] = { "STMTRS", "CCSTMTRS", "INVSTMTRS" };
    for (int kind = OFXStatement::BANK; kind <= OFXStatement::INVESTMENT; ++kind) {
        std::vector<const Node*> nodes;
        ofx->find_all(statement_tags[kind], nodes);
        for (const Node* node : nodes) {
            OFXStatement stmt;
            stmt.org      = org;
            stmt.fid      = fid;
            stmt.intu_bid = intu_bid;
            read_statement(node, static_cast<OFXStatement::KIND>(kind), stmt);
            statements.push_back(stmt);
        }
    }

    if (statements.empty()) {
        error = _("The file does not contain any account statement.");
        return false;
    }
    return true;
}
