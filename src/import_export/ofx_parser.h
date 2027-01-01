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

#pragma once

#include <vector>
#include <wx/string.h>

// QFX (Quicken Web Connect) and QBO (QuickBooks Web Connect) files are OFX files
// with a few additional INTU.* tags. This reader supports both OFX 1.x (SGML,
// where the end tags of fields are optional) and OFX 2.x (XML).
// It depends only on wxBase, i.e., neither on the GUI nor on the database.

struct OFXTransaction
{
    wxString fitid;          // never empty: it is synthesized if missing in the file
    wxString type;           // TRNTYPE, e.g., DEBIT, CREDIT, CHECK
    wxString date;           // ISO date (YYYY-MM-DD); empty if invalid
    double   amount = 0.0;   // signed; negative is money out
    bool     amount_ok = false;
    wxString amount_text;    // as in the file
    wxString name;           // NAME or PAYEE/NAME
    wxString memo;
    wxString check_num;
    wxString orig_currency;  // set only if the transaction has its own currency
};

struct OFXStatement
{
    enum KIND { BANK = 0, CREDIT_CARD, INVESTMENT };

    KIND     kind = BANK;
    wxString org;            // FI/ORG
    wxString fid;            // FI/FID
    wxString intu_bid;       // INTU.BID (QFX and QBO only)
    wxString bank_id;        // routing number, or institution/transit number
    wxString branch_id;
    wxString account_id;
    wxString account_type;   // CHECKING, SAVINGS, MONEYMRKT, CREDITLINE, CD; empty for cards
    wxString currency;       // ISO 4217 code
    wxString start_date;     // ISO date or empty
    wxString end_date;       // ISO date or empty
    bool     has_balance = false;
    double   balance = 0.0;  // LEDGERBAL, as in the file
    // Credit cards only: the balance is money owed, whatever its sign in the file.
    // Institutions disagree on the sign, hence this is a guess which can be changed.
    bool     balance_owed = false;
    wxString balance_date;   // ISO date or empty
    int      unsupported_count = 0; // investment trades, which are not read
    std::vector<OFXTransaction> transactions;

    // Institution name, or empty if the file does not identify it.
    wxString institution() const;
    // Human readable kind of account, e.g., "Savings" (not translated).
    wxString type_label() const;
    // Last four characters of the account number.
    wxString account_suffix() const;
    // Whether the sign of the balance is uncertain, see `balance_owed`.
    bool has_uncertain_sign() const;
    // Balance as in MMEX, i.e., negative if money is owed.
    double signed_balance() const;
    // Balance before the first transaction, such that the account agrees with the
    // balance reported by the institution. Returns false if it cannot be calculated.
    bool opening_balance(double& value) const;
    // Date of the first transaction, or start of the statement; empty if unknown.
    wxString first_date() const;
};

class OFXParser
{
public:
    // Reads every statement (account) in the file.
    // Returns false and sets `error` if the content is not a usable OFX file.
    static bool parse(const char* data, size_t length,
        std::vector<OFXStatement>& statements, wxString& error
    );

    // Account number without spaces and dashes, in upper case.
    static wxString normalize_account_id(const wxString& account_id);
    static bool parse_amount(const wxString& text, double& value);
    static wxString parse_date(const wxString& text);
};
