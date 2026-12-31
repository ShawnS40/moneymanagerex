/*******************************************************
OFX Import Module for Money Manager Ex
Copyright (C) 2025 joshuammex
xAI's GROK was leveraged in the creation of this module.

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

#include "base/_defs.h"
#include <wx/grid.h>
#include <wx/event.h>
#include <wx/file.h>
#include <wx/filedlg.h>
#include <wx/log.h>
#include <wx/msgdlg.h>
#include <wx/regex.h>
#include <wx/settings.h>
#include <wx/timectrl.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>
#include <climits>
#include <cmath>

#include "model/AccountModel.h"
#include "model/CategoryModel.h"
#include "model/CurrencyModel.h"
#include "model/TrxModel.h"
#include "model/PayeeModel.h"

#include "ofx_import_gui.h"
#include "payeematchandmerge.h"
#include "util/mmNavigatorList.h"

wxBEGIN_EVENT_TABLE(mmOFXImportDialog, wxDialog)
EVT_BUTTON(wxID_OPEN, mmOFXImportDialog::OnBrowse)
EVT_BUTTON(wxID_OK, mmOFXImportDialog::OnImport)
EVT_CHECKBOX(wxID_ANY, mmOFXImportDialog::OnUseFuzzyMatchingToggled)
wxEND_EVENT_TABLE()

wxBEGIN_EVENT_TABLE(mmOFXImportSummaryDialog, wxDialog)
EVT_BUTTON(wxID_OK, mmOFXImportSummaryDialog::OnOK)
wxEND_EVENT_TABLE()

wxBEGIN_EVENT_TABLE(mmPayeeSelectionDialog, wxDialog)
    EVT_RADIOBUTTON(ID_USE_EXISTING, mmPayeeSelectionDialog::OnUseExistingPayee)
    EVT_RADIOBUTTON(ID_CREATE_NEW,   mmPayeeSelectionDialog::OnCreateNewPayee)
    EVT_CHECKBOX(wxID_ANY,           mmPayeeSelectionDialog::OnUpdateRegex)
    EVT_BUTTON(wxID_OK,              mmPayeeSelectionDialog::OnOK)
    EVT_BUTTON(wxID_CANCEL,          mmPayeeSelectionDialog::OnCancel)
    EVT_CHOICE(wxID_ANY,             mmPayeeSelectionDialog::OnPayeeChoice)
    EVT_BUTTON(ID_TITLE_CASE,        mmPayeeSelectionDialog::OnTitleCase)
    EVT_GRID_LABEL_LEFT_CLICK(       mmPayeeSelectionDialog::OnGridLabelLeftClick)
    EVT_BUTTON(ID_UPDATE_CATEGORY,   mmPayeeSelectionDialog::OnUpdateCategoryToggle)
    EVT_BUTTON(ID_INSERT_ROW,        mmPayeeSelectionDialog::OnInsertRow)
    EVT_BUTTON(ID_DELETE_ROW,        mmPayeeSelectionDialog::OnDeleteRow)
    EVT_CHOICE(wxID_ANY,             mmPayeeSelectionDialog::OnCategorySelection)
    EVT_SET_FOCUS(                   mmPayeeSelectionDialog::OnCategoryFocus)
    EVT_INIT_DIALOG(                 mmPayeeSelectionDialog::OnInitDialog)
    EVT_BUTTON(wxID_CANCEL,          mmPayeeSelectionDialog::OnCancel)
wxEND_EVENT_TABLE()

wxString DecodeHTMLEntities(const wxString& input)
{
    wxString result = input;
    result.Replace("&amp;", "&");
    result.Replace("&lt;", "<");
    result.Replace("&gt;", ">");
    result.Replace("&quot;", "\"");
    result.Replace("&apos;", "'");
    return result;
}



void mmPayeeSelectionDialog::OnCategorySelection(wxCommandEvent& WXUNUSED(event))
{
    int sel = categoryChoice_->GetSelection();
    long long selectedCategoryId = GetSelectedCategoryID();
    if (selectedCategoryId == -1)
    {
        updateCategoryButton_->Enable(false);
        updateCategoryButton_->SetToolTip(_tu("Unable to set “Uncategorized” as the default category for the payee"));
    }
    else
    {
        updateCategoryButton_->Enable(true);
        updateCategoryButton_->SetToolTip(_tu("Toggle to update payee’s default category (P) or apply to this transaction only"));
    }
    categoryManuallyChanged_ = true; // Mark as manually changed
    wxLogDebug("Category manually changed to '%s' (ID=%lld)", categoryChoice_->GetString(sel), selectedCategoryId);
}

void mmPayeeSelectionDialog::OnInitDialog(wxInitDialogEvent& event)
{
    event.Skip();
}

void mmPayeeSelectionDialog::OnCategoryFocus(wxFocusEvent& event)
{
    event.Skip();
}

void mmPayeeSelectionDialog::UpdateOKButton(wxCommandEvent& /*event*/)
{
    if (okButton_)
    {
        if (useExistingRadio_->GetValue())
        {
            int selection = payeeChoice_->GetSelection();
            wxInt64ClientData* clientData = selection != wxNOT_FOUND ? dynamic_cast<wxInt64ClientData*>(payeeChoice_->GetClientObject(selection)) : nullptr;
            bool validSelection = clientData && clientData->GetValue() != -1;
            okButton_->Enable(validSelection && !payeeChoice_->GetStringSelection().IsEmpty());
        }
        else
        {
            okButton_->Enable(!newPayeeTextCtrl_->GetValue().IsEmpty());
        }
    }
}

void mmPayeeSelectionDialog::OnUseExistingPayee(wxCommandEvent& /*event*/)
{
    payeeSizer_->Detach(newPayeeLabel_);
    payeeSizer_->Detach(newPayeeTextCtrl_->GetContainingSizer());
    payeeSizer_->Insert(0, existingPayeeLabel_, 0, wxLEFT | wxRIGHT | wxTOP, 5);
    payeeSizer_->Insert(1, payeeChoice_, 0, wxALL | wxEXPAND, 2);

    payeeChoice_->Enable(true);
    existingPayeeLabel_->Show(true);
    payeeChoice_->Show(true);
    newPayeeTextCtrl_->Enable(false);
    titleCaseButton_->Enable(false);
    newPayeeLabel_->Show(false);
    newPayeeTextCtrl_->GetContainingSizer()->Show(false);

    updateCategoryButton_->Enable(true);
    updateCategoryButton_->Show(true);
    updateRegexCheckBox_->Enable(true);
    updateRegexCheckBox_->SetValue(false);
    shouldUpdateRegex_ = false;
    memoAdded_ = false;
    regexGrid_->EnableEditing(updateRegexCheckBox_->IsChecked());
    regexGrid_->Enable(true);
    insertRowButton_->Enable(updateRegexCheckBox_->IsChecked());
    deleteRowButton_->Enable(updateRegexCheckBox_->IsChecked() && regexGrid_->GetNumberRows() > 0);
    selectedPayee_ = payeeChoice_->GetStringSelection();

    if (regexGrid_->GetNumberRows() > 0)
        regexGrid_->DeleteRows(0, regexGrid_->GetNumberRows());
    regexGrid_->AppendRows(1);
    wxInt64ClientData* clientData = dynamic_cast<wxInt64ClientData*>(payeeChoice_->GetClientObject(payeeChoice_->GetSelection()));
    LoadRegexPatterns(clientData);
    wxCommandEvent evt;
    UpdateOKButton(evt);
    OnPayeeChoice(evt);
    Layout();
}

void mmPayeeSelectionDialog::OnCreateNewPayee(wxCommandEvent& /*event*/)
{
    payeeSizer_->Detach(existingPayeeLabel_);
    payeeSizer_->Detach(payeeChoice_);
    payeeSizer_->Insert(0, newPayeeLabel_, 0, wxLEFT | wxRIGHT | wxTOP, 5);
    payeeSizer_->Insert(1, newPayeeTextCtrl_->GetContainingSizer(), 0, wxALL | wxEXPAND, 2);

    payeeChoice_->Enable(false);
    existingPayeeLabel_->Show(false);
    payeeChoice_->Show(false);
    newPayeeTextCtrl_->Enable(true);
    titleCaseButton_->Enable(true);
    newPayeeLabel_->Show(true);
    newPayeeTextCtrl_->GetContainingSizer()->Show(true);

    updateCategoryButton_->Enable(false);
    updateCategoryButton_->Show(false);
    updateRegexCheckBox_->Enable(true);
    updateRegexCheckBox_->SetValue(true);
    shouldUpdateRegex_ = true;
    regexGrid_->EnableEditing(true);
    regexGrid_->Enable(true);
    insertRowButton_->Enable(true);
    deleteRowButton_->Enable(regexGrid_->GetNumberRows() > 0);
    selectedPayee_ = newPayeeTextCtrl_->GetValue();

    if (regexGrid_->GetNumberRows() > 0)
        regexGrid_->DeleteRows(0, regexGrid_->GetNumberRows());
    regexGrid_->AppendRows(1);
    regexGrid_->SetCellValue(0, 0, regexPattern_);
    deleteRowButton_->Enable(regexGrid_->GetNumberRows() > 0);
    wxCommandEvent evt;
    UpdateOKButton(evt);
    Layout();
}

void mmPayeeSelectionDialog::OnUpdateCategoryToggle(wxCommandEvent& /*event*/)
{
    updatePayeeCategory_ = !updatePayeeCategory_;
    updateCategoryButton_->SetLabel(updatePayeeCategory_ ? "P*" : "P");
}

void mmPayeeSelectionDialog::OnUpdateRegex(wxCommandEvent& /*event*/)
{
    shouldUpdateRegex_ = updateRegexCheckBox_->IsChecked();
    wxLogDebug("OnUpdateRegex: shouldUpdateRegex_ = %d, rows = %d", shouldUpdateRegex_, regexGrid_->GetNumberRows());
    regexGrid_->EnableEditing(shouldUpdateRegex_);
    regexGrid_->Enable(shouldUpdateRegex_);
    insertRowButton_->Enable(shouldUpdateRegex_);
    deleteRowButton_->Enable(shouldUpdateRegex_ && regexGrid_->GetNumberRows() > 0);

    if (shouldUpdateRegex_)
    {
        if (useExistingRadio_->GetValue() && !memoAdded_)
        {
            wxLogDebug("OnUpdateRegex: Adding memo, current rows = %d", regexGrid_->GetNumberRows());
            if (regexGrid_->GetNumberRows() == 0 || (regexGrid_->GetNumberRows() > 0 && regexGrid_->GetCellValue(0, 0).IsEmpty()))
            {
                if (regexGrid_->GetNumberRows() == 0)
                {
                    regexGrid_->AppendRows(1);
                    regexGrid_->ForceRefresh();
                }
                if (0 < regexGrid_->GetNumberRows() && 0 < regexGrid_->GetNumberCols())
                {
                    regexGrid_->SetCellValue(0, 0, regexPattern_);
                }
            }
            else if (regexGrid_->GetNumberRows() > 0)
            {
                regexGrid_->AppendRows(1);
                int newRow = regexGrid_->GetNumberRows() - 1;
                if (newRow < regexGrid_->GetNumberRows() && 0 < regexGrid_->GetNumberCols())
                {
                    regexGrid_->SetCellValue(newRow, 0, regexPattern_);
                }
            }
            memoAdded_ = true;
            wxLogDebug("OnUpdateRegex: Memo added, now %d rows", regexGrid_->GetNumberRows());
            regexGrid_->ForceRefresh();
        }
    }
    else
    {
        wxLogDebug("OnUpdateRegex: Resetting grid, current rows = %d", regexGrid_->GetNumberRows());
        if (useExistingRadio_->GetValue())
        {
            wxInt64ClientData* clientData = dynamic_cast<wxInt64ClientData*>(payeeChoice_->GetClientObject(payeeChoice_->GetSelection()));
            LoadRegexPatterns(clientData);
        }
        else
        {
            if (regexGrid_->GetNumberRows() > 0)
            {
                regexGrid_->DeleteRows(0, regexGrid_->GetNumberRows());
                regexGrid_->ForceRefresh();
            }
            regexGrid_->AppendRows(1);
            if (0 < regexGrid_->GetNumberRows() && 0 < regexGrid_->GetNumberCols())
            {
                regexGrid_->SetCellValue(0, 0, regexPattern_);
            }
            regexGrid_->ForceRefresh();
        }
        memoAdded_ = false;
        wxLogDebug("OnUpdateRegex: Reset complete, now %d rows", regexGrid_->GetNumberRows());
    }

    deleteRowButton_->Enable(shouldUpdateRegex_ && regexGrid_->GetNumberRows() > 0);
}

void mmPayeeSelectionDialog::OnInsertRow(wxCommandEvent& /*event*/)
{
    if (!regexGrid_->IsEnabled() || !regexGrid_->IsEditable())
        return;

    regexGrid_->AppendRows(1);
    deleteRowButton_->Enable(regexGrid_->GetNumberRows() > 0);
}

void mmPayeeSelectionDialog::OnDeleteRow(wxCommandEvent& /*event*/)
{
    if (!regexGrid_->IsEnabled() || !regexGrid_->IsEditable())
        return;

    wxArrayInt selectedRows = regexGrid_->GetSelectedRows();
    if (selectedRows.IsEmpty())
    {
        wxMessageBox(_("Please select a row to delete."), _("Error"), wxOK | wxICON_WARNING);
        return;
    }

    int rowToDelete = selectedRows[0];
    regexGrid_->DeleteRows(rowToDelete, 1);
    deleteRowButton_->Enable(regexGrid_->GetNumberRows() > 0);
}

void mmPayeeSelectionDialog::OnTitleCase(wxCommandEvent& /*event*/)
{
    wxString text = newPayeeTextCtrl_->GetValue();
    if (text.IsEmpty())
        return;

    wxString result;
    bool capitalizeNext = true;
    for (size_t i = 0; i < text.Length(); ++i)
    {
        if (capitalizeNext && wxIsalpha(text[i]))
        {
            result += wxToupper(text[i]);
            capitalizeNext = false;
        }
        else
        {
            result += wxTolower(text[i]);
            capitalizeNext = !wxIsalpha(text[i]);
        }
    }
    newPayeeTextCtrl_->SetValue(result);
}

void mmPayeeSelectionDialog::OnOK(wxCommandEvent& WXUNUSED(event))
{
    if (useExistingRadio_->GetValue()) {
        int selection = payeeChoice_->GetSelection();
        // 0 is the blank entry
        if (selection == wxNOT_FOUND || selection == 0) {
            wxMessageBox(_("Please select an existing payee."),
                _("Error"), wxOK | wxICON_ERROR
            );
            return;
        }
        selectedPayee_ = payeeChoice_->GetString(selection);
    }
    else {
        selectedPayee_ = newPayeeTextCtrl_->GetValue();
    }
    wxLogDebug("OnOK: Selected payee='%s'", selectedPayee_);
    if (selectedPayee_.IsEmpty()) {
        wxMessageBox(_("Please select an existing payee or enter a new payee name."),
            _("Error"), wxOK | wxICON_ERROR
        );
        return;
    }

    long long selectedCategoryId = GetSelectedCategoryID();
    bool shouldUpdateCategory = updatePayeeCategory_;
    PayeeData* payee_n = PayeeModel::instance().unsafe_search_cache_n(
        PayeeCol::PAYEENAME(selectedPayee_)
    );

    // Handle existing payee category update
    if (useExistingRadio_->GetValue()
        && shouldUpdateCategory
        && payee_n && categoryManuallyChanged_
    ) {
        if (selectedCategoryId != payee_n->m_category_id_n.GetValue()) {
            payee_n->m_category_id_n = selectedCategoryId;
            PayeeModel::instance().unsafe_update_data_n(payee_n);
            wxLogDebug("Updated payee '%s' category to ID=%lld",
                selectedPayee_, selectedCategoryId
            );
        }
    }

    // Handle regex pattern updates
    if (shouldUpdateRegex_) {
        std::vector<wxString> patterns;
        for (int i = 0; i < regexGrid_->GetNumberRows(); ++i) {
            wxString pattern = regexGrid_->GetCellValue(i, 0).Trim().Trim(false);
            if (!pattern.IsEmpty()) {
                // We should check if the apostrophe is mid-string I think. Needs some more refactoring.
                if (pattern.Contains("*")) {
                    pattern.Replace("*", ".*", true);
                    pattern.Replace("..*", ".*", true);
                }
                wxRegEx re(pattern, wxRE_ADVANCED);
                if (!re.IsValid()) {
                    wxMessageBox(wxString::Format(
                        _tu("Invalid regular expression “%1$s” in row %2$d: please correct the pattern"),
                        pattern, i + 1
                    ), _("Error"), wxOK | wxICON_ERROR);
                    return;
                }
                patterns.push_back(pattern);
            }
        }

        if (!patterns.empty()) {
            rapidjson::Document doc;
            doc.SetObject();
            rapidjson::Document::AllocatorType& allocator = doc.GetAllocator();
            for (size_t i = 0; i < patterns.size(); ++i) {
                wxString key = wxString::Format("%zu", i);
                rapidjson::Value k(key.mb_str(), allocator);
                rapidjson::Value v(patterns[i].mb_str(), allocator);
                doc.AddMember(k, v, allocator);
            }
            rapidjson::StringBuffer buffer;
            rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
            doc.Accept(writer);
            regexPattern_ = wxString::FromUTF8(buffer.GetString());
            wxLogDebug("OnOK: Regex pattern set to '%s'", regexPattern_);

            if (!payee_n && createNewRadio_->GetValue()) {
                PayeeData new_payee_d = PayeeData();
                new_payee_d.m_name          = selectedPayee_;
                new_payee_d.m_category_id_n = selectedCategoryId;
                new_payee_d.m_pattern       = regexPattern_;
                PayeeModel::instance().add_data_n(new_payee_d);
                payee_n = PayeeModel::instance().unsafe_get_idN_data_n(new_payee_d.m_id);
                wxLogDebug("Saved regex pattern for payee '%s'", selectedPayee_);
            }
            else if (payee_n) {
                payee_n->m_pattern = regexPattern_;
                PayeeModel::instance().unsafe_update_data_n(payee_n);
                wxLogDebug("Saved regex pattern for payee '%s'", selectedPayee_);
            }
        }
        else {
            regexPattern_ = "{}";
            if (payee_n) {
                payee_n->m_pattern = regexPattern_;
                PayeeModel::instance().unsafe_update_data_n(payee_n);
            }
        }
    }
    else if (createNewRadio_->GetValue() && !payee_n) {
        PayeeData new_payee_d = PayeeData();
        new_payee_d.m_name          = selectedPayee_;
        new_payee_d.m_category_id_n = selectedCategoryId;
        PayeeModel::instance().add_data_n(new_payee_d);
        payee_n = PayeeModel::instance().unsafe_get_idN_data_n(new_payee_d.m_id);
        wxLogDebug("Created new payee '%s' with category ID=%lld", selectedPayee_, selectedCategoryId);
    }

    // Reset categoryManuallyChanged_ if not persisting the change
    if (!shouldUpdateCategory) {
        categoryManuallyChanged_ = false;
        wxLogDebug("Reset categoryManuallyChanged_ to false as category update not persisted");
    }
    else if (shouldUpdateCategory && payee_n) {
        wxLogDebug("Keeping categoryManuallyChanged_ = true as category was updated for payee '%s'", selectedPayee_);
    }

    // Notify parent dialog to reload regex mappings if necessary
    mmOFXImportDialog* parentDialog = dynamic_cast<mmOFXImportDialog*>(GetParent());
    if (parentDialog && (shouldUpdateRegex_ || (payee_n && shouldUpdateCategory))) {
        parentDialog->loadRegexMappings();
        wxLogDebug("Triggered parent dialog to reload regex mappings");
    }

    EndModal(wxID_OK);
}

void mmPayeeSelectionDialog::OnCancel(wxCommandEvent& /*event*/)
{
    shouldCancelImport_ = true;
    EndModal(wxID_CANCEL);
}

void mmPayeeSelectionDialog::OnGridLabelLeftClick(wxGridEvent& event)
{
    int row = event.GetRow();
    int col = event.GetCol();
    if (row >= 0 && col >= 0)
    {
        wxString cellValue = regexGrid_->GetCellValue(row, col);
        if (!cellValue.IsEmpty())
            regexGrid_->SetToolTip(cellValue);
        else
            regexGrid_->UnsetToolTip();
    }
    event.Skip();
}

void mmPayeeSelectionDialog::LoadRegexPatterns(wxInt64ClientData* payeeIdData)
{
    wxLogDebug("LoadRegexPatterns: Starting with %d rows", regexGrid_->GetNumberRows());
    if (regexGrid_->GetNumberRows() > 0)
    {
        regexGrid_->DeleteRows(0, regexGrid_->GetNumberRows());
        regexGrid_->ForceRefresh(); // Ensure grid updates its state
    }
    wxLogDebug("LoadRegexPatterns: Cleared to %d rows", regexGrid_->GetNumberRows());

    int64_t payeeId = payeeIdData ? payeeIdData->GetValue() : -1;
    const PayeeData* payee_n = (payeeId >= 0)
        ? PayeeModel::instance().get_idN_data_n(payeeId)
        : nullptr;
    if (payee_n && !payee_n->m_pattern.IsEmpty()) {
        rapidjson::Document j_doc;
        j_doc.Parse(payee_n->m_pattern.mb_str());
        if (!j_doc.HasParseError() && j_doc.IsObject()) {
            int row = 0;
            for (rapidjson::Value::ConstMemberIterator itr = j_doc.MemberBegin(); itr != j_doc.MemberEnd(); ++itr) {
                if (itr->value.IsString()) {
                    wxString pattern = wxString::FromUTF8(itr->value.GetString());
                    if (!pattern.IsEmpty()) {
                        regexGrid_->AppendRows(1);
                        if (row < regexGrid_->GetNumberRows() && 0 < regexGrid_->GetNumberCols()) {
                            regexGrid_->SetCellValue(row, 0, pattern);
                            row++;
                        }
                    }
                }
            }
            if (row > 0) {
                wxLogDebug("LoadRegexPatterns: Loaded %d patterns", row);
                regexGrid_->ForceRefresh();
                return;
            }
        }
    }

    regexGrid_->AppendRows(1);
    if (0 < regexGrid_->GetNumberRows() && 0 < regexGrid_->GetNumberCols()) {
        regexGrid_->SetCellValue(0, 0, "");
    }
    wxLogDebug("LoadRegexPatterns: Set 1 blank row, now %d rows", regexGrid_->GetNumberRows());
    regexGrid_->ForceRefresh();
}

void mmPayeeSelectionDialog::LoadRegexPatterns(const wxString& payeeName)
{
    if (regexGrid_->GetNumberRows() > 0)
        regexGrid_->DeleteRows(0, regexGrid_->GetNumberRows());

    const PayeeData* payee_n = PayeeModel::instance().search_cache_n(
        PayeeCol::PAYEENAME(payeeName)
    );
    if (payee_n && !payee_n->m_pattern.IsEmpty()) {
        rapidjson::Document j_doc;
        j_doc.Parse(payee_n->m_pattern.mb_str());
        if (!j_doc.HasParseError() && j_doc.IsObject()) {
            int row = 0;
            for (rapidjson::Value::ConstMemberIterator itr = j_doc.MemberBegin(); itr != j_doc.MemberEnd(); ++itr) {
                if (itr->value.IsString()) {
                    wxString pattern = wxString::FromUTF8(itr->value.GetString());
                    if (!pattern.IsEmpty()) {
                        regexGrid_->AppendRows(1);
                        regexGrid_->SetCellValue(row, 0, pattern);
                        row++;
                    }
                }
            }
            if (row > 0)
                return;
        }
    }

    regexGrid_->AppendRows(1);
    regexGrid_->SetCellValue(0, 0, "");
    regexGrid_->SetCellValue(1, 0, "");
}

void mmPayeeSelectionDialog::AddCategoryToChoice(
    wxChoice* choice,
    long long categId,
    const std::map<long long,
    CategoryData>& catMap,
    int level
) {
    auto it = catMap.find(categId);
    if (it == catMap.end())
        return;

    const CategoryData& category = it->second;
    wxString indent;
    for (int i = 0; i < level; ++i)
        indent += "  ";
    wxString itemText = indent + category.m_name;

    wxString clientData = wxString::Format("%lld", categId);
    choice->Append(itemText, new wxStringClientData(clientData));

    for (const auto& child : catMap)
    {
        if (child.second.m_parent_id_n.GetValue() == categId)
            AddCategoryToChoice(choice, child.first, catMap, level + 1);
    }
}

mmPayeeSelectionDialog::mmPayeeSelectionDialog(
    wxWindow* parent,
    const wxString& memo,
    const wxString& suggestedPayeeName,
    const wxString& fitid,
    const wxString& date,
    const wxString& amount,
    const wxString& transType,
    int currentTransaction,
    int newTransactions,
    wxLongLong importStartTime,
    double matchConfidence,
    const wxString& matchMethod,
    int totalTransactions
) :
    wxDialog(parent, wxID_ANY,
        _("Payee Confirmation Required"),
        wxDefaultPosition, wxDefaultSize,
        wxCAPTION | wxCLOSE_BOX | wxRESIZE_BORDER
    ),
    matchConfidence_(matchConfidence),
    matchMethod_(matchMethod),
    confidenceLabel_(nullptr),
    suggestedPayeeName_(suggestedPayeeName),
    useExistingRadio_(nullptr),
    createNewRadio_(nullptr),
    payeeChoice_(nullptr),
    newPayeeTextCtrl_(nullptr),
    titleCaseButton_(nullptr),
    categoryChoice_(nullptr),
    updateRegexCheckBox_(nullptr),
    regexGrid_(nullptr),
    okButton_(nullptr),
    updateCategoryButton_(nullptr),
    insertRowButton_(nullptr),
    deleteRowButton_(nullptr),
    existingPayeeLabel_(nullptr),
    newPayeeLabel_(nullptr),
    payeeSizer_(nullptr),
    selectedPayee_(suggestedPayeeName),
    regexPattern_(memo),
    shouldUpdateRegex_(false),
    updatePayeeCategory_(false),
    memoAdded_(false),
    currentTransaction_(currentTransaction),
    newTransactions_(newTransactions),
    importStartTime_(importStartTime),
    categoryManuallyChanged_(false),
    totalTransactions_(totalTransactions),
    memo_(memo)
{
    wxLogDebug("PayeeSelectionDialog: Initialized with current=%d, new=%d, total=%d",
        currentTransaction_, newTransactions_, totalTransactions_
    );

    wxBoxSizer* mainSizer = new wxBoxSizer(wxVERTICAL);

    // Progress and ETA
    wxLongLong currentTime = wxGetUTCTimeMillis();
    double elapsedTimeSec = (currentTime - importStartTime_).ToDouble() / 1000.0;
    double avgTimePerTrans = (currentTransaction_ > 0) ?
        elapsedTimeSec / currentTransaction_
        : 0.0;
    int remainingTrans = totalTransactions_ - currentTransaction_;
    double estimatedTimeSec = avgTimePerTrans * remainingTrans;
    double estimatedTimeMin = estimatedTimeSec / 60.0;

    wxStaticText* progressLabel = new wxStaticText(this, wxID_ANY,
        wxString::Format(_("Transaction %1$d of %2$d (%3$d total in file)"),
            currentTransaction_ + 1, newTransactions_, totalTransactions_
        )
    );
    mainSizer->Add(progressLabel, 0, wxALL, 5);
    wxString etaText = (avgTimePerTrans > 0)
        ? wxString::Format(_("Estimated completion time: %.1f minutes"), estimatedTimeMin)
        : _tu("Estimating time…");
    mainSizer->Add(new wxStaticText(this, wxID_ANY, etaText), 0, wxALL, 5);

    // Transaction info
    mainSizer->Add(new wxStaticText(this, wxID_ANY, wxString::Format(_("Financial Institution Transaction Identification (FITID): %s"), fitid)), 0, wxLEFT | wxRIGHT | wxTOP, 5);
    mainSizer->Add(new wxStaticText(this, wxID_ANY, wxString::Format(_("Date: %s"), date)), 0, wxALL, 5);
    mainSizer->Add(new wxStaticText(this, wxID_ANY, wxString::Format(_("Amount: %s"), amount)), 0, wxALL, 5);
    mainSizer->Add(new wxStaticText(this, wxID_ANY, wxString::Format(_("Type: %s"), transType)), 0, wxALL, 5);

    // Create regex grid but don't yet add sizer
    regexGrid_ = new wxGrid(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxHSCROLL | wxVSCROLL);
    regexGrid_->CreateGrid(1, 1);
    regexGrid_->SetColLabelValue(0, _("Regex Pattern"));
    regexGrid_->SetDefaultColSize(300);
    regexGrid_->SetColMinimalWidth(0, 50);
    regexGrid_->EnableGridLines(true);
    regexGrid_->EnableEditing(true);
    regexGrid_->SetDefaultCellBackgroundColour(*wxWHITE);
    regexGrid_->SetLabelBackgroundColour(GetBackgroundColour());
    regexGrid_->SetDefaultEditor(new wxGridCellTextEditor());
    regexGrid_->SetScrollRate(10, 10);

    // Show original memo and match result
    mainSizer->Add(new wxStaticText(this, wxID_ANY, wxString::Format(_("Memo: %s"), memo_)), 0, wxALL, 5);
    if (matchMethod_ == "None" || suggestedPayeeName_ == memo_) {
        mainSizer->Add(new wxStaticText(this, wxID_ANY, _("No matching payee found.")), 0, wxALL, 5);
        confidenceLabel_ = new wxStaticText(this, wxID_ANY, wxString::Format(_("Match Confidence: %.1f%% (%s)"), matchConfidence_, matchMethod_));
        mainSizer->Add(confidenceLabel_, 0, wxALL, 5);
    }
    // Show suggested payee and confidence only if confidence > 50%
    else if (matchConfidence_ > 50.0) {
        mainSizer->Add(new wxStaticText(this, wxID_ANY, wxString::Format(_tu("Suggested Payee: “%s”"), suggestedPayeeName_)), 0, wxALL, 5);
        confidenceLabel_ = new wxStaticText(this, wxID_ANY, wxString::Format(_("Match Confidence: %.1f%% (%s)"), matchConfidence_, matchMethod_));
        mainSizer->Add(confidenceLabel_, 0, wxALL, 5);

        // Load regex patterns for the suggested payee
        wxInt64ClientData* suggestedPayeeIdData = nullptr;
        if (!suggestedPayeeName_.IsEmpty()) {
            for (int64 payee_id : PayeeModel::instance().find_id_a(
                PayeeCol::WHERE_PAYEENAME(OP_EQ, suggestedPayeeName_)
            )) {
                suggestedPayeeIdData = new wxInt64ClientData(payee_id.GetValue());
                break;
            }
        }
        LoadRegexPatterns(suggestedPayeeIdData);
        delete suggestedPayeeIdData;
    }
    // If confidence <= 50%, neither suggested payee nor confidence is shown

    mainSizer->Add(new wxStaticText(this, wxID_ANY,
        _("Do you want to use an existing payee or create a new one?")
    ), 0, wxALL, 5);

    useExistingRadio_ = new wxRadioButton(this, ID_USE_EXISTING,
        _("Use Existing Payee"),
        wxDefaultPosition, wxDefaultSize,
        wxRB_GROUP
    );
    createNewRadio_ = new wxRadioButton(this, ID_CREATE_NEW, _("Create New Payee"));
    useExistingRadio_->SetValue(true);
    mainSizer->Add(useExistingRadio_, 0, wxALL, 5);
    mainSizer->Add(createNewRadio_, 0, wxALL, 5);

    // Payee Selection Section
    payeeSizer_ = new wxBoxSizer(wxVERTICAL);
    existingPayeeLabel_ = new wxStaticText(this, wxID_ANY, _("Select Existing Payee:"));
    payeeChoice_ = new wxChoice(this, wxID_ANY);

    // Add a blank entry as the first item with ID -1
    payeeChoice_->Append("", new wxInt64ClientData(-1));
    int suggestedPayeeIndex = wxNOT_FOUND;

    for (const PayeeData& payee_d : PayeeModel::instance().find_data_a(
        TableClause::ORDERBY(PayeeCol::NAME_PAYEENAME)
    )) {
        int index = payeeChoice_->Append(
            payee_d.m_name,
            new wxInt64ClientData(payee_d.m_id.GetValue())
        );
        // Only pre-select the suggested payee if confidence > 50%
        if (matchConfidence_ > 50.0 && payee_d.m_name.IsSameAs(suggestedPayeeName_, false))
            suggestedPayeeIndex = index;
    }

    // Set selection only if we have a suggested payee with confidence > 50%
    if (suggestedPayeeIndex != wxNOT_FOUND) {
        payeeChoice_->SetSelection(suggestedPayeeIndex);
        wxLogDebug("PayeeSelectionDialog: Pre-selected suggested payee '%s' at index %d (confidence %.1f%%)", suggestedPayeeName_, suggestedPayeeIndex,
                   matchConfidence_);
    }
    else {
        payeeChoice_->SetSelection(0); // Select the blank entry by default
        wxLogDebug("PayeeSelectionDialog: No pre-selection (confidence %.1f%% ≤ 50%% or no match), defaulting to blank entry", matchConfidence_);
    }

    payeeSizer_->Add(existingPayeeLabel_, 0, wxLEFT | wxRIGHT | wxTOP, 5);
    payeeSizer_->Add(payeeChoice_, 0, wxALL | wxEXPAND, 2);

    newPayeeLabel_ = new wxStaticText(this, wxID_ANY, _("New Payee Name:"));
    newPayeeTextCtrl_ = new wxTextCtrl(this, wxID_ANY, memo_); // Changed from suggestedPayeeName_ to memo_
    titleCaseButton_ = new wxButton(this, ID_TITLE_CASE, "&T", wxDefaultPosition, wxSize(25, -1));
    titleCaseButton_->SetToolTip(_("Convert to Title Case"));
    wxBoxSizer* newPayeeInnerSizer = new wxBoxSizer(wxHORIZONTAL);
    newPayeeInnerSizer->Add(newPayeeTextCtrl_, 1, wxEXPAND, 0);
    newPayeeInnerSizer->Add(titleCaseButton_, 0, wxLEFT | wxALIGN_CENTER_VERTICAL, 5);

    mainSizer->Add(payeeSizer_, 0, wxEXPAND);

    categoryChoice_ = new wxChoice(this, wxID_ANY);
    categoryChoice_->Append(_("Uncategorized"), new wxStringClientData("-1"));
    CategoryModel::DataA cat_a = CategoryModel::instance().find_data_a(
        TableClause::ORDERBY(CategoryCol::NAME_CATEGNAME)
    );
    categoryMap.clear();
    for (const auto& cat_d : cat_a) {
        categoryMap[cat_d.m_id.GetValue()] = cat_d;
    }
    for (const auto& cat_d : cat_a) {
        if (cat_d.m_parent_id_n.GetValue() == -1)
            AddCategoryToChoice(categoryChoice_, cat_d.m_id.GetValue(), categoryMap, 0);
    }
    categoryChoice_->SetSelection(0);

    updateCategoryButton_ = new wxButton(this, ID_UPDATE_CATEGORY, "&P", wxDefaultPosition, wxSize(25, -1));
    updateCategoryButton_->SetToolTip(_tu("Toggle to update payee’s default category (P) or apply to this transaction only"));
    wxBoxSizer* categoryButtonSizer = new wxBoxSizer(wxHORIZONTAL);
    categoryButtonSizer->Add(categoryChoice_, 1, wxEXPAND, 0);
    categoryButtonSizer->Add(updateCategoryButton_, 0, wxLEFT | wxALIGN_CENTER_VERTICAL, 5);
    mainSizer->Add(new wxStaticText(this, wxID_ANY, _("Select Category for Payee:")), 0, wxLEFT | wxRIGHT | wxTOP, 5);
    mainSizer->Add(categoryButtonSizer, 0, wxALL | wxEXPAND, 2);

    updateRegexCheckBox_ = new wxCheckBox(this, wxID_ANY, _("Define/Update Regex Patterns"));
    mainSizer->Add(updateRegexCheckBox_, 0, wxALL, 5);

    mainSizer->Add(new wxStaticText(this, wxID_ANY, _("Edit Regex Patterns:")), 0, wxLEFT | wxRIGHT | wxTOP, 5);
    mainSizer->Add(regexGrid_, 1, wxALL | wxEXPAND, 2);

    wxBoxSizer* regexButtonSizer = new wxBoxSizer(wxHORIZONTAL);
    insertRowButton_ = new wxButton(this, ID_INSERT_ROW, _("&Insert Row"));
    deleteRowButton_ = new wxButton(this, ID_DELETE_ROW, _("&Delete Row"));
    regexButtonSizer->Add(insertRowButton_, 0, wxRIGHT, 5);
    regexButtonSizer->Add(deleteRowButton_, 0, wxRIGHT, 5);
    mainSizer->Add(regexButtonSizer, 0, wxLEFT | wxRIGHT | wxBOTTOM, 5);

    wxBoxSizer* buttonSizer = new wxBoxSizer(wxHORIZONTAL);
    okButton_ = new wxButton(this, wxID_OK, _("&OK"));
    buttonSizer->Add(okButton_, 0, wxALL, 5);
    buttonSizer->Add(new wxButton(this, wxID_CANCEL, _("&Cancel")), 0, wxALL, 5);
    mainSizer->Add(buttonSizer, 0, wxALIGN_CENTER | wxALL, 5);

    SetSizer(mainSizer);
    SetMinSize(wxSize(450, 680));
    SetSize(wxSize(450, 680));
    Layout();

    payeeChoice_->Enable(true);
    existingPayeeLabel_->Show(true);
    payeeChoice_->Show(true);
    newPayeeTextCtrl_->Enable(false);
    titleCaseButton_->Enable(false);
    newPayeeLabel_->Show(false);
    newPayeeInnerSizer->Show(false);
    updateCategoryButton_->Enable(true);
    updateRegexCheckBox_->Enable(true);
    regexGrid_->EnableEditing(updateRegexCheckBox_->IsChecked());
    regexGrid_->Enable(false);
    insertRowButton_->Enable(false);
    deleteRowButton_->Enable(false);

    newPayeeTextCtrl_->Bind(wxEVT_TEXT, &mmPayeeSelectionDialog::UpdateOKButton, this);
    categoryChoice_->Bind(wxEVT_CHOICE, &mmPayeeSelectionDialog::OnCategorySelection, this);
    categoryChoice_->Bind(wxEVT_SET_FOCUS, &mmPayeeSelectionDialog::OnCategoryFocus, this);

    regexGrid_->Bind(wxEVT_SIZE, [this](wxSizeEvent& event) {
        int dialogWidth = GetClientSize().GetWidth();
        int scrollbarWidth = wxSystemSettings::GetMetric(wxSYS_VSCROLL_X);
        int padding = (10 * 2 + 2 * 2);
        int availableWidth = dialogWidth - padding - scrollbarWidth - 50;

        if (availableWidth > 50)
            regexGrid_->SetColSize(0, availableWidth);
        else
            regexGrid_->SetColSize(0, 50);
        regexGrid_->ForceRefresh();
        event.Skip();
    });

    int dialogWidth = GetClientSize().GetWidth();
    int scrollbarWidth = wxSystemSettings::GetMetric(wxSYS_VSCROLL_X);
    int padding = (10 * 2 + 2 * 2);
    int initialWidth = dialogWidth - padding - scrollbarWidth - 50;
    if (initialWidth > 50)
        regexGrid_->SetColSize(0, initialWidth);
    else
        regexGrid_->SetColSize(0, 50);
    regexGrid_->ForceRefresh();

    wxCommandEvent evt;
    UpdateOKButton(evt);
}

void mmPayeeSelectionDialog::OnPayeeChoice(wxCommandEvent& event)
{
    int selection = payeeChoice_->GetSelection();
    if (selection == wxNOT_FOUND || selection == 0) // Blank entry
        return;

    wxString selectedPayeeName = payeeChoice_->GetString(selection);
    wxInt64ClientData* clientData = dynamic_cast<wxInt64ClientData*>(payeeChoice_->GetClientObject(selection));
    if (!clientData) {
        wxLogError("No client data for payee '%s'", selectedPayeeName);
        return;
    }

    int64_t payeeId = clientData->GetValue();
    const PayeeData* payee_n = PayeeModel::instance().get_idN_data_n(payeeId);
    if (payee_n) {
        // Always update the category to the payee's default, regardless of manual changes
        long long payeeCategoryId = payee_n->m_category_id_n.GetValue();
        for (unsigned int i = 0; i < categoryChoice_->GetCount(); ++i) {
            wxStringClientData* data = dynamic_cast<wxStringClientData*>(categoryChoice_->GetClientObject(i));
            if (data) {
                long long categId;
                if (data->GetData().ToLongLong(&categId) && categId == payeeCategoryId) {
                    categoryChoice_->SetSelection(i);
                    wxLogDebug("Reset category to '%s' (ID=%lld) for payee '%s'", categoryChoice_->GetString(i), categId, selectedPayeeName);
                    break;
                }
            }
        }
        // If no match found, default to Uncategorized
        if (categoryChoice_->GetSelection() == wxNOT_FOUND) {
            categoryChoice_->SetSelection(0); // Assuming 0 is "Uncategorized"
            wxLogDebug("No matching category found for payee '%s', set to Uncategorized", selectedPayeeName);
        }
    }
    else {
        // If payee not found, default to Uncategorized
        categoryChoice_->SetSelection(0);
        wxLogDebug("Payee '%s' not found, set category to Uncategorized", selectedPayeeName);
    }

    if (useExistingRadio_->GetValue()) {
        LoadRegexPatterns(clientData);
    }

    UpdateOKButton(event);
    // Reset categoryManuallyChanged_ to false since we're overriding any manual change
    categoryManuallyChanged_ = false;
    wxLogDebug("Reset categoryManuallyChanged_ to false after payee change to '%s'", selectedPayeeName);
    event.Skip();
}

mmOFXImportDialog::mmOFXImportDialog(wxWindow* parent)
    : wxDialog(parent, wxID_ANY, _("Import OFX, QFX or QBO file"), wxDefaultPosition, wxDefaultSize, wxCAPTION | wxCLOSE_BOX | wxMINIMIZE_BOX | wxRESIZE_BORDER), fileNameCtrl_(nullptr),
      statementsPanel_(nullptr), autoPayeeCheckBox_(nullptr), payeeRegExCheckBox_(nullptr), useFuzzyMatchingCheckBox_(nullptr), fuzzyConfidenceChoice_(nullptr),
      markFuzzyFollowUpCheckBox_(nullptr), transferCategId_(-1), importStartTime_(0), promptFuzzyConfirmationCheckBox_(nullptr)
{
    wxBoxSizer* mainSizer = new wxBoxSizer(wxVERTICAL);

    mainSizer->Add(new wxStaticText(this, wxID_ANY, _("&OFX, QFX or QBO File:")), 0, wxALL, 5);
    fileNameCtrl_ = new wxTextCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, wxTE_READONLY);
    wxButton* browseButton = new wxButton(this, wxID_OPEN, _tu("&Browse…"));
    wxBoxSizer* fileSizer = new wxBoxSizer(wxHORIZONTAL);
    fileSizer->Add(fileNameCtrl_, 1, wxALL | wxEXPAND, 5);
    fileSizer->Add(browseButton, 0, wxALL, 5);
    mainSizer->Add(fileSizer, 0, wxEXPAND);

    // Filled by ShowStatements() with the accounts found in the file
    statementsPanel_ = new wxPanel(this, wxID_ANY);
    statementsPanel_->SetSizer(new wxBoxSizer(wxVERTICAL));
    mainSizer->Add(statementsPanel_, 0, wxEXPAND);

    autoPayeeCheckBox_ = new wxCheckBox(this, wxID_ANY,
        _("Create &new payees from the file without asking")
    );
    autoPayeeCheckBox_->SetValue(true);
    mainSizer->Add(autoPayeeCheckBox_, 0, wxALL, 5);

    payeeRegExCheckBox_ = new wxCheckBox(this, wxID_ANY,
        _("Use &existing regex patterns to automatically match payees"),
        wxDefaultPosition, wxDefaultSize
    );
    payeeRegExCheckBox_->SetValue(true);
    mainSizer->Add(payeeRegExCheckBox_, 0, wxALL, 5);

    useFuzzyMatchingCheckBox_ =
        new wxCheckBox(this, wxID_ANY,
            _("Use &fuzzy payee matching if exact match and regex matching are unsuccessful"),
            wxDefaultPosition, wxDefaultSize
        );
    useFuzzyMatchingCheckBox_->SetValue(true);
    mainSizer->Add(useFuzzyMatchingCheckBox_, 0, wxALL, 5);

    mainSizer->Add(
        new wxStaticText(this, wxID_ANY, _("Minimum Fuzzy Match &Confidence Level:")),
        0, wxALL, 5
    );
    fuzzyConfidenceChoice_ = new wxChoice(this, wxID_ANY);
    for (int i = 100; i >= 40; i -= 1) {
        wxString label = wxString::Format("%d%%", i);
        fuzzyConfidenceChoice_->Append(label, new wxStringClientData(wxString::Format("%d", i)));
        if (i == 85)
            fuzzyConfidenceChoice_->SetSelection(fuzzyConfidenceChoice_->GetCount() - 1);
    }
    fuzzyConfidenceChoice_->Enable(useFuzzyMatchingCheckBox_->IsChecked());
    mainSizer->Add(fuzzyConfidenceChoice_, 0, wxALL | wxEXPAND, 5);

    markFuzzyFollowUpCheckBox_ = new wxCheckBox(this, wxID_ANY,
        _tu("&Mark transactions automatically imported with Fuzzy Match as “Follow Up”"),
        wxDefaultPosition, wxDefaultSize
    );
    markFuzzyFollowUpCheckBox_->SetValue(false);
    mainSizer->Add(markFuzzyFollowUpCheckBox_, 0, wxALL, 5);

    promptFuzzyConfirmationCheckBox_ = new wxCheckBox(this, wxID_ANY,
        _("Prompt to &confirm each fuzzy match"),
        wxDefaultPosition, wxDefaultSize
    );
    promptFuzzyConfirmationCheckBox_->SetValue(false);
    mainSizer->Add(promptFuzzyConfirmationCheckBox_, 0, wxALL, 5);

    wxBoxSizer* buttonSizer = new wxBoxSizer(wxHORIZONTAL);
    buttonSizer->Add(new wxButton(this, wxID_OK, _("&Import")), 0, wxALL, 5);
    buttonSizer->Add(new wxButton(this, wxID_CANCEL, _("&Cancel")), 0, wxALL, 5);
    mainSizer->Add(buttonSizer, 0, wxALIGN_CENTER | wxALL, 5);

    SetSizer(mainSizer);
    ShowStatements();

    useFuzzyMatchingCheckBox_->Bind(
        wxEVT_CHECKBOX,
        &mmOFXImportDialog::OnUseFuzzyMatchingToggled,
        this
    );

    CategoryModel::DataA cat_a = CategoryModel::instance().find_data_a(
        CategoryCol::WHERE_CATEGNAME(OP_EQ, "Transfer")
    );
    if (!cat_a.empty()) {
        transferCategId_ = cat_a[0].m_id.GetValue();
    }
    else {
        wxLogWarning("Transfer category not found in database. Transfers may not display correctly.");
    }

    loadRegexMappings();
}

double mmOFXImportDialog::GetMinFuzzyConfidence() const
{
    wxStringClientData* data = static_cast<wxStringClientData*>(
        fuzzyConfidenceChoice_->GetClientObject(fuzzyConfidenceChoice_->GetSelection())
    );
    // Default if no data passed
    double confidence = 95.0;
    if (data) {
        data->GetData().ToDouble(&confidence);
    }
    return confidence;
}

mmOFXImportDialog::~mmOFXImportDialog()
{
    // Clear the map to release any held strings
    payeeRegexMap_.clear();
}

void mmOFXImportDialog::OnUseFuzzyMatchingToggled(wxCommandEvent& /*event*/)
{
    fuzzyConfidenceChoice_->Enable(useFuzzyMatchingCheckBox_->IsChecked());
}

void mmOFXImportDialog::loadRegexMappings()
{
    payeeRegexMap_.clear();
    for (const auto& payee_d : PayeeModel::instance().find_data_a(
        TableClause::ORDERBY(PayeeCol::s_primary_name)
    )) {
        if (payee_d.m_pattern.IsEmpty())
            continue;

        rapidjson::Document j_doc;
        j_doc.Parse(payee_d.m_pattern.mb_str());
        if (j_doc.HasParseError() || !j_doc.IsObject())
            continue;

        for (rapidjson::Value::ConstMemberIterator itr = j_doc.MemberBegin();
            itr != j_doc.MemberEnd();
            ++itr
        ) {
            if (!itr->value.IsString())
                continue;

            wxString pattern = wxString::FromUTF8(itr->value.GetString());
            if (pattern.IsEmpty())
                continue;

            wxString normalizedPattern = pattern;
            if (normalizedPattern.Contains("*")) {
                normalizedPattern.Replace("*", ".*", true);
                normalizedPattern.Replace("..*", ".*", true);
            }
            payeeRegexMap_[normalizedPattern] = payee_d.m_name;
        }
    }
}

void mmOFXImportDialog::OnBrowse(wxCommandEvent& /*event*/)
{
    wxFileDialog dlg(this,
        _("Choose OFX, QFX or QBO file"),
        wxEmptyString, wxEmptyString,
        _("Bank files (*.ofx;*.qfx;*.qbo)") + "|*.ofx;*.qfx;*.qbo;*.OFX;*.QFX;*.QBO|"
            + _("All files") + "|" + wxFileSelectorDefaultWildcardStr,
        wxFD_OPEN | wxFD_FILE_MUST_EXIST
    );
    if (dlg.ShowModal() != wxID_OK)
        return;

    fileNameCtrl_->ChangeValue(LoadFile(dlg.GetPath()) ? dlg.GetPath() : wxString());
    fileNameCtrl_->SetInsertionPointEnd();
    ShowStatements();
}

bool mmOFXImportDialog::LoadFile(const wxString& filePath)
{
    statements_.clear();

    wxString error;
    wxFile file(filePath);
    if (!file.IsOpened())
        error = _("The file cannot be opened.");
    else {
        std::vector<char> data(static_cast<size_t>(file.Length()));
        const ssize_t count = data.empty() ? 0 : file.Read(data.data(), data.size());
        if (count == wxInvalidOffset)
            error = _("The file cannot be read.");
        else
            OFXParser::parse(data.data(), static_cast<size_t>(count), statements_, error);
    }

    if (!error.empty()) {
        wxMessageBox(filePath + "\n\n" + error, _("Error"), wxOK | wxICON_ERROR, this);
        return false;
    }
    return true;
}

// Show what is known about each account in the file, and where it will be imported.
void mmOFXImportDialog::ShowStatements()
{
    accountChoices_.clear();
    owedChecks_.clear();
    wxSizer* sizer = statementsPanel_->GetSizer();
    sizer->Clear(true);

    if (statements_.empty()) {
        sizer->Add(new wxStaticText(statementsPanel_, wxID_ANY,
            _("The institution, account type, currency and balance are read from the file.")
        ), 0, wxALL, 5);
    }

    const AccountModel::DataA account_a = AccountModel::instance().find_data_a(
        TableClause::ORDERBY(AccountCol::NAME_ACCOUNTNAME)
    );

    for (const auto& stmt : statements_) {
        const wxString institution = stmt.institution();
        wxString text = wxString::Format("%s, %s, %s, %s",
            institution.empty() ? _("Institution not named in the file") : institution,
            wxGetTranslation(stmt.type_label()),
            wxString::Format(_("account ending in %s"), stmt.account_suffix()),
            stmt.currency
        );
        text += "\n" + wxString::Format(_("%zu transactions"), stmt.transactions.size());
        if (!stmt.start_date.empty() && !stmt.end_date.empty())
            text += wxString::Format(_(", %1$s to %2$s"), stmt.start_date, stmt.end_date);
        if (stmt.has_balance && !stmt.has_uncertain_sign())
            text += wxString::Format(_(", balance %.2f"), stmt.balance);
        if (stmt.kind == OFXStatement::INVESTMENT)
            text += "\n" + _("Only cash transactions can be imported from an investment account, not trades.");

        wxStaticText* label = new wxStaticText(statementsPanel_, wxID_ANY, "");
        label->SetLabelText(text);
        sizer->Add(label, 0, wxLEFT | wxRIGHT | wxTOP, 5);

        // The client data is the account id, or -1 for a new account, or 0 to skip.
        wxChoice* choice = new wxChoice(statementsPanel_, wxID_ANY);
        choice->Append(_("Do not import"), new wxStringClientData("0"));
        choice->SetSelection(0);
        if (stmt.kind != OFXStatement::INVESTMENT) {
            choice->SetSelection(choice->Append(
                wxString::Format(_("Create new account: %s"), NewAccountName(stmt)),
                new wxStringClientData("-1")
            ));
        }
        const AccountData* match_n = FindAccount(stmt);
        const int64 match_id = match_n ? match_n->m_id : int64(-1);
        for (const auto& account_d : account_a) {
            const int idx = choice->Append(account_d.m_name,
                new wxStringClientData(wxString::Format("%lld", account_d.m_id.GetValue()))
            );
            if (account_d.m_id == match_id)
                choice->SetSelection(idx);
        }
        sizer->Add(choice, 0, wxALL | wxEXPAND, 5);
        accountChoices_.push_back(choice);

        wxCheckBox* owed_check = nullptr;
        if (stmt.has_uncertain_sign()) {
            owed_check = new wxCheckBox(statementsPanel_, wxID_ANY, wxString::Format(
                _("The balance of %.2f is money owed (clear this if the card has a credit)"),
                std::fabs(stmt.balance)
            ));
            owed_check->SetValue(stmt.balance_owed);
            sizer->Add(owed_check, 0, wxLEFT | wxRIGHT | wxBOTTOM, 5);
        }
        owedChecks_.push_back(owed_check);
    }

    SetMinSize(wxDefaultSize);
    GetSizer()->Layout();
    GetSizer()->SetSizeHints(this);
    SetSize(wxMax(GetSize().GetWidth(), FromDIP(560)), GetSize().GetHeight());
    Layout();
}

const AccountData* mmOFXImportDialog::FindAccount(const OFXStatement& stmt) const
{
    const wxString account_num = OFXParser::normalize_account_id(stmt.account_id);
    if (account_num.empty())
        return nullptr;

    int64 best_id = -1;
    int best_score = -1;
    for (const auto& account_d : AccountModel::instance().find_data_a()) {
        if (OFXParser::normalize_account_id(account_d.m_num) != account_num)
            continue;
        // Different institutions may use the same number.
        const wxString institution = stmt.institution();
        const int score = (account_d.is_open() ? 1 : 0)
            + (!institution.empty() && account_d.m_held_at.IsSameAs(institution, false) ? 2 : 0);
        if (score > best_score) {
            best_score = score;
            best_id = account_d.m_id;
        }
    }
    return best_id > 0 ? AccountModel::instance().get_idN_data_n(best_id) : nullptr;
}

wxString mmOFXImportDialog::NewAccountName(const OFXStatement& stmt) const
{
    wxString name = stmt.institution() + " "
        + wxGetTranslation(stmt.type_label()) + " "
        + stmt.account_suffix();
    name.Trim(true).Trim(false);

    wxString unique_name = name;
    for (int i = 2; AccountModel::instance().get_name_data_n(unique_name); ++i)
        unique_name = wxString::Format("%s (%d)", name, i);
    return unique_name;
}

int64 mmOFXImportDialog::CreateAccount(const OFXStatement& stmt)
{
    int type_id = mmNavigatorItem::TYPE_ID_CHECKING;
    if (stmt.kind == OFXStatement::CREDIT_CARD)
        type_id = mmNavigatorItem::TYPE_ID_CREDIT_CARD;
    else if (stmt.account_type == "CREDITLINE")
        type_id = mmNavigatorItem::TYPE_ID_LOAN;
    else if (stmt.account_type == "CD")
        type_id = mmNavigatorItem::TYPE_ID_TERM;
    wxString type_name = mmNavigatorList::instance().type_name(type_id);

    // Prefer a custom account type with the same name, e.g., "Savings"
    const wxString type_label = stmt.type_label();
    for (mmNavigatorItem* item = mmNavigatorList::instance().getFirstAccount();
        item;
        item = mmNavigatorList::instance().getNextAccount(item)
    ) {
        if (item->dbaccid.IsSameAs(type_label, false)) {
            type_name = item->dbaccid;
            break;
        }
    }

    const CurrencyData* currency_n = CurrencyModel::instance().get_symbol_data_n(stmt.currency);
    if (!currency_n)
        currency_n = CurrencyModel::instance().get_base_data_n();
    if (!currency_n)
        return -1;

    const wxString first_date = stmt.first_date();
    AccountData new_account_d = AccountData();
    new_account_d.m_name        = NewAccountName(stmt);
    new_account_d.m_type_       = type_name;
    new_account_d.m_favorite    = AccountFavorite(true);
    new_account_d.m_currency_id = currency_n->m_id;
    new_account_d.m_num         = stmt.account_id;
    new_account_d.m_held_at     = stmt.institution();
    new_account_d.m_open_date   = first_date.empty() ? mmDate::today() : mmDate(first_date);
    stmt.opening_balance(new_account_d.m_open_balance);

    const std::pair<wxString, wxString> details[] = {
        { _("Account type"),        wxGetTranslation(type_label) },
        { _("Bank or routing number"), stmt.bank_id },
        { _("Branch"),              stmt.branch_id },
        { _("Institution ID"),      stmt.fid.empty() ? stmt.intu_bid : stmt.fid }
    };
    for (const auto& detail : details) {
        if (!detail.second.empty())
            new_account_d.m_notes += detail.first + ": " + detail.second + "\n";
    }
    new_account_d.m_notes.Trim();

    if (!AccountModel::instance().add_data_n(new_account_d))
        return -1;
    return new_account_d.m_id;
}

// Fill in the blanks of an existing account, such that it is found automatically
// next time. Never overwrite what the user has entered.
void mmOFXImportDialog::CompleteAccount(int64 account_id, const OFXStatement& stmt)
{
    const AccountData* account_n = AccountModel::instance().get_idN_data_n(account_id);
    if (!account_n)
        return;

    AccountData account_d = *account_n;
    if (account_d.m_num.empty())
        account_d.m_num = stmt.account_id;
    if (account_d.m_held_at.empty())
        account_d.m_held_at = stmt.institution();
    if (account_d.m_num != account_n->m_num || account_d.m_held_at != account_n->m_held_at)
        AccountModel::instance().update_data_n(account_d);
}

void mmOFXImportDialog::OnImport(wxCommandEvent& /*event*/)
{
    if (statements_.empty()) {
        wxMessageBox(_("No OFX file selected."), _("Error"), wxOK | wxICON_ERROR);
        return;
    }

    std::vector<long long> account_ids;
    bool has_selection = false;
    for (size_t i = 0; i < statements_.size(); ++i) {
        const wxStringClientData* data = dynamic_cast<wxStringClientData*>(
            accountChoices_[i]->GetClientObject(accountChoices_[i]->GetSelection())
        );
        long long account_id = 0;
        if (data)
            data->GetData().ToLongLong(&account_id);
        account_ids.push_back(account_id);
        if (account_id != 0)
            has_selection = true;

        const CurrencyData* currency_n = account_id > 0
            ? AccountModel::instance().get_id_currency_p(account_id)
            : CurrencyModel::instance().get_symbol_data_n(statements_[i].currency);
        const wxString symbol = currency_n ? currency_n->m_symbol : wxString();
        if (account_id != 0 && !statements_[i].currency.empty() && symbol != statements_[i].currency) {
            const wxString question = account_id > 0
                ? wxString::Format(
                    _("The file is in %1$s, but the account \"%2$s\" is in %3$s. Import anyway?"),
                    statements_[i].currency, accountChoices_[i]->GetStringSelection(), symbol
                )
                : wxString::Format(
                    _("The currency %s is not defined. Create the account in the base currency?"),
                    statements_[i].currency
                );
            if (wxMessageBox(question, _("Import"), wxYES_NO | wxNO_DEFAULT | wxICON_WARNING, this) != wxYES)
                return;
        }
    }
    if (!has_selection) {
        wxMessageBox(_("No account selected."), _("Error"), wxOK | wxICON_ERROR);
        return;
    }

    importStartTime_ = wxGetUTCTimeMillis();
    importedIds_.clear();
    std::vector<OFXImportResult> importResults;
    OFXImportStats stats;
    wxArrayString accountNotes;

    for (size_t i = 0; i < statements_.size(); ++i) {
        if (owedChecks_[i])
            statements_[i].balance_owed = owedChecks_[i]->GetValue();
        const OFXStatement& stmt = statements_[i];
        if (account_ids[i] == 0)
            continue;

        const bool is_new = account_ids[i] < 0;
        int64 account_id = account_ids[i];
        if (is_new)
            account_id = CreateAccount(stmt);
        else
            CompleteAccount(account_id, stmt);
        const AccountData* account_n = AccountModel::instance().get_idN_data_n(account_id);
        if (!account_n) {
            wxMessageBox(_("The account cannot be created."), _("Error"), wxOK | wxICON_ERROR);
            break;
        }

        const int imported = stats.importedTransactions;
        const bool completed = ImportTransactions(stmt, account_id, importResults, stats);

        account_n = AccountModel::instance().get_idN_data_n(account_id);
        wxString note = wxString::Format(is_new
                ? _("%1$s (new account): %2$d imported")
                : _("%1$s: %2$d imported"),
            account_n->m_name, stats.importedTransactions - imported
        );
        if (stmt.has_balance) {
            const wxString date = stmt.balance_date.empty() ? mmDate::today().isoDate() : stmt.balance_date;
            note += "\n    " + wxString::Format(
                _("Balance on %1$s: %2$.2f at the institution, %3$.2f here"),
                date, stmt.signed_balance(),
                AccountModel::instance().get_data_balance_to_date(*account_n, mmDate(date))
            );
        }
        accountNotes.Add(note);

        if (!completed)
            break; // canceled by the user
    }

    // Always show summary, even if canceled
    mmOFXImportSummaryDialog summaryDlg(this, importResults, stats, accountNotes, importStartTime_);
    summaryDlg.ShowModal();

    EndModal(wxID_OK);
}

// Some institutions reuse a FITID for unrelated transactions, hence the FITID
// is not sufficient. A transaction may have been edited after it was imported,
// hence do not require that everything is equal.
bool mmOFXImportDialog::IsDuplicate(const OFXTransaction& trx, int64 account_id) const
{
    TrxModel::DataA trx_a = TrxModel::instance().find_data_a(
        TrxCol::WHERE_TRANSACTIONNUMBER(OP_EQ, trx.fitid)
    );
    for (const auto& trx_d : trx_a) {
        if (trx_d.m_account_id != account_id && !(trx_d.is_transfer() && trx_d.m_to_account_id_n == account_id))
            continue;
        const double amount = trx_d.m_account_id == account_id ? trx_d.m_amount : trx_d.m_to_amount;
        const bool same_amount = fabs(amount - fabs(trx.amount)) < 0.005;
        const bool same_date = trx_d.m_isoDate() == trx.date;
        if (importedIds_.count(trx_d.m_id) > 0 ? (same_amount && same_date) : (same_amount || same_date))
            return true;
    }
    return false;
}

wxString mmOFXImportDialog::getPayeeName(
    const wxString& memo,
    bool& usedRegex,
    wxString& regexPattern,
    double& matchConfidence,
    wxString& matchMethod,
    wxString& matchRegexPattern
) {
    wxLogDebug("getPayeeName: Starting with memo='%s'", memo);

    PayeeMatchAndMerge matcher;
    std::vector<PayeeMatchResult> matchResults;
    bool matchFound = matcher.MatchPayee(memo, PayeeMatchMode::BEST_MATCH, matchResults);

    usedRegex = false;
    regexPattern = wxEmptyString;
    matchConfidence = 0.0;
    matchMethod = "None";
    matchRegexPattern = "";

    if (matchFound && !matchResults.empty()) {
        const PayeeMatchResult& bestMatch = matchResults[0];
        wxString candidatePayeeName = bestMatch.Name;
        long long candidatePayeeID = bestMatch.PayeeID;
        matchConfidence = bestMatch.MatchConfidence;
        matchMethod = bestMatch.matchMethod;
        usedRegex = (matchMethod == "Regex");
        if (usedRegex == true) {
            matchRegexPattern = bestMatch.regexPattern;
        }

        wxLogDebug("getPayeeName: Best match from PayeeMatchAndMerge: Name='%s', ID=%lld, Method='%s', Confidence=%.1f%%",
            candidatePayeeName,
            candidatePayeeID,
            matchMethod,
            matchConfidence
        );

        // Validate the PayeeID and check if it's a true exact match
        const PayeeData* payee_n = PayeeModel::instance().get_idN_data_n(
            candidatePayeeID
        );
        if (payee_n && payee_n->m_id.GetValue() == candidatePayeeID) {
            wxString dbPayeeName = payee_n->m_name;
            if (matchMethod == "Exact" || memo.IsSameAs(dbPayeeName, false)) {
                matchMethod = "Exact";
                matchConfidence = 100.0;
                usedRegex = false;
                wxLogDebug("getPayeeName: Confirmed exact match by ID=%lld, Name='%s'",
                    candidatePayeeID, dbPayeeName
                );
                return dbPayeeName;
            }
            else if (!dbPayeeName.IsSameAs(candidatePayeeName, false)) {
                wxLogWarning("getPayeeName: PayeeID=%lld mismatch: Expected '%s', Found '%s'",
                    candidatePayeeID,
                    candidatePayeeName,
                    dbPayeeName
                );
                // Use database name but keep original matchMethod
                return dbPayeeName;
            }
            wxLogDebug("getPayeeName: Returning '%s', Confidence=%.1f%%, Method='%s' (ID=%lld validated)",
                candidatePayeeName, matchConfidence, matchMethod, candidatePayeeID
            );
            return candidatePayeeName;
        }
        else {
            wxLogWarning("getPayeeName: PayeeID=%lld from match not found in database, using Name='%s', Method='%s'",
                candidatePayeeID, candidatePayeeName, matchMethod
            );
            if (matchMethod == "Exact") {
                matchConfidence = 100.0; // Trust PayeeMatchAndMerge's exact match
                wxLogDebug("getPayeeName: Exact match assumed despite ID not found: '%s'",
                    candidatePayeeName
                );
            }
            return candidatePayeeName;
        }

        if (matchMethod == "Fuzzy" && !useFuzzyMatchingCheckBox_->IsChecked()) {
            wxLogDebug("Fuzzy matching disabled, rejecting fuzzy match: '%s', Confidence=%.1f%%",
                candidatePayeeName, matchConfidence
            );
            return memo;
        }

        if (usedRegex && payee_n && !payee_n->m_pattern.IsEmpty()) {
            rapidjson::Document doc;
            doc.Parse(payee_n->m_pattern.mb_str());
            if (!doc.HasParseError() && doc.IsObject()) {
                for (rapidjson::Value::ConstMemberIterator itr = doc.MemberBegin(); itr != doc.MemberEnd(); ++itr) {
                    if (itr->value.IsString()) {
                        wxString pattern = wxString::FromUTF8(itr->value.GetString());
                        wxRegEx re(pattern, wxRE_ADVANCED | wxRE_ICASE);
                        if (re.IsValid() && re.Matches(memo)) {
                            regexPattern = pattern;
                            break;
                        }
                    }
                }
            }
            if (regexPattern.IsEmpty()) {
                wxLogWarning("No matching regex pattern found in '%s' for memo '%s'",
                    payee_n->m_pattern, memo
                );
            }
        }

        wxLogDebug("getPayeeName: Returning '%s', Confidence=%.1f%%, Method='%s'",
            candidatePayeeName, matchConfidence, matchMethod
        );
        return candidatePayeeName;
    }

    wxLogDebug("getPayeeName: No match found, defaulting to memo: '%s'", memo);
    return memo;
}

// Returns false if the import is canceled by the user.
bool mmOFXImportDialog::ImportTransactions(
    const OFXStatement& stmt,
    int64 account_id,
    std::vector<OFXImportResult>& results,
    OFXImportStats& stats
) {
    const AccountData* account = AccountModel::instance().get_idN_data_n(account_id);
    if (!account)
        return false;
    const wxString accountName = account->m_name;

    double minFuzzyConfidence = GetMinFuzzyConfidence();
    bool markFuzzyFollowUp = markFuzzyFollowUpCheckBox_->IsChecked();

    const int totalTransactions = static_cast<int>(stmt.transactions.size());
    int newTransactions = 0;
    for (const auto& ofx_trx : stmt.transactions) {
        if (!IsDuplicate(ofx_trx, account_id))
            newTransactions++;
    }
    stats.totalTransactions += totalTransactions;

    int transactionIndex = 0;
    for (const auto& ofx_trx : stmt.transactions) {
        const wxString& fitid = ofx_trx.fitid;
        const wxString& memo = ofx_trx.memo;
        const double amount = ofx_trx.amount;
        // The name is the payee; some institutions provide only a memo.
        wxString payeeText = ofx_trx.name.empty() ? memo : ofx_trx.name;
        if (payeeText.empty())
            payeeText = _("Unknown Payee");

        OFXImportResult result;
        result.account = accountName;
        result.fitid = fitid;
        result.date = ofx_trx.date;
        result.amount = ofx_trx.amount_text;
        result.ofxPayee = payeeText;
        result.usedRegex = false;
        result.imported = false;
        result.matchMode = "None";
        result.matchConfidence = 0.0;

        if (!ofx_trx.amount_ok || ofx_trx.date.empty()) {
            result.importedPayee = ofx_trx.amount_ok ? "INVALID DATE" : "INVALID AMOUNT";
            stats.skippedErrors++;
            results.push_back(result);
            continue;
        }

        wxDateTime date = mmDate(ofx_trx.date).dateTime(); // the time is set to noon

        wxString notes = memo;
        if (!ofx_trx.check_num.empty())
            notes += (notes.empty() ? "" : "\n") + wxString::Format(_("Check number: %s"), ofx_trx.check_num);
        if (!ofx_trx.orig_currency.empty() && ofx_trx.orig_currency != stmt.currency)
            notes += (notes.empty() ? "" : "\n") + wxString::Format(_("Original currency: %s"), ofx_trx.orig_currency);

        TrxData new_trx_d = TrxData();
        new_trx_d.m_datetime   = mmDateTime(date);
        new_trx_d.m_account_id = account_id;
        new_trx_d.m_amount     = fabs(amount);
        new_trx_d.m_number     = result.fitid;
        new_trx_d.m_notes      = notes;

        bool isTransfer = false;
        if (IsDuplicate(ofx_trx, account_id)) {
            result.imported      = false;
            result.importedPayee = "DUPLICATE";
            stats.skippedDuplicates++;
            results.push_back(result);
            //transactionIndex++;
            // Skip if duplicate in current account
            continue;
        }

        // Only check other accounts if no duplicate in current account
        TrxModel::DataA existing_trx_a = TrxModel::instance().find_data_a(
            // CHECK: fitid may be empty and TRANSACTIONNUMBER may be NULL
            TrxCol::WHERE_TRANSACTIONNUMBER(OP_EQ, fitid)
        );
        if (!existing_trx_a.empty()) {
            for (auto& existing_trx_d : existing_trx_a) {
                if (importedIds_.count(existing_trx_d.m_id) > 0 && existing_trx_d.is_transfer())
                    continue;
                if (!existing_trx_d.is_deleted() && existing_trx_d.m_account_id != account_id) {
                    // Potential new transfer
                    double existingAmount = existing_trx_d.m_amount;
                    mmDate existingDate = existing_trx_d.m_date();
                    double adjustedExistingAmount = existing_trx_d.is_withdrawal()
                        ? -existingAmount
                        : existingAmount;
                    double compAmt = fabs(adjustedExistingAmount + amount);
                    int compDate = abs((date - existingDate.dateTime()).GetDays());
                    if (compAmt < 0.01 && compDate <= 7) {
                        if (existing_trx_d.is_transfer()) {
                            wxLogWarning("FITID='%s' is a transfer from %lld to %lld, not updating", fitid, existing_trx_d.m_account_id,
                                         existing_trx_d.m_to_account_id_n);
                            stats.skippedErrors++;
                            result.imported = false;
                            result.importedPayee = "TRANSFER CONFLICT";
                            isTransfer = true;
                        }
                        else {
                            if (existing_trx_d.is_withdrawal() && amount > 0) {
                                existing_trx_d.m_type = TrxType(TrxType::e_transfer);
                                existing_trx_d.m_to_account_id_n = account_id;
                                existing_trx_d.m_amount = existingAmount;
                                existing_trx_d.m_to_amount = amount;
                            }
                            else if (existing_trx_d.is_deposit() && amount < 0) {
                                existing_trx_d.m_type = TrxType(TrxType::e_transfer);
                                existing_trx_d.m_to_account_id_n = existing_trx_d.m_account_id;
                                existing_trx_d.m_account_id = account_id;
                                existing_trx_d.m_amount = fabs(amount);
                                existing_trx_d.m_to_amount = existingAmount;
                            }
                            else {
                                wxLogWarning("FITID='%s' incompatible (Existing=%s, New=%.2f), skipping", fitid, existing_trx_d.m_type.key(), amount);
                                stats.skippedErrors++;
                                result.imported = false;
                                result.importedPayee = "TRANSFER ERROR";
                                isTransfer = true;
                                results.push_back(result);
                                transactionIndex++;
                                break;
                            }

                            existing_trx_d.m_payee_id_n = -1;
                            existing_trx_d.m_category_id_n = transferCategId_;
                            existing_trx_d.m_notes = "Existing: " + existing_trx_d.m_notes + "\nUpdated: " + memo;

                            try {
                                TrxModel::instance().save_trx_n(existing_trx_d);
                                result.imported = true;
                                stats.importedTransactions++;
                                result.transType = "Transfer";
                                result.importedPayee = AccountModel::instance().get_idN_data_n(existing_trx_d.m_account_id)->m_name;
                                result.category = "Transfer";
                                result.matchMode = "Transfer";
                                stats.autoImportedCount++;
                                wxLogDebug("Updated FITID='%s' to Transfer from %lld to %lld", fitid, existing_trx_d.m_account_id, existing_trx_d.m_to_account_id_n);
                            }
                            catch (const wxSQLite3Exception& e) {
                                wxLogError("Failed to update FITID='%s': %s", fitid, e.GetMessage());
                                result.imported = false;
                                stats.skippedErrors++;
                            }
                            isTransfer = true;
                        }
                        results.push_back(result);
                        transactionIndex++;
                        break;
                    }
                }
            }
            if (isTransfer)
                continue; // Skip creating a new transaction
        }

        if (!isTransfer) {
            new_trx_d.m_type = TrxType((amount >= 0)
                ? TrxType::e_deposit
                : TrxType::e_withdrawal
            );
            result.transType = new_trx_d.m_type.key();

            double matchConfidence = 0.0;
            wxString matchMethod;
            bool usedRegex;
            wxString matchRegexPattern;
            wxString payeeName = getPayeeName(
                payeeText, usedRegex, result.regexPattern,
                matchConfidence, matchMethod, matchRegexPattern
            );
            if (matchMethod != "Exact" && matchMethod != "Regex" && !memo.empty() && memo != payeeText) {
                // The merchant may be in the memo, and existing patterns are based on it.
                double memoConfidence = 0.0;
                wxString memoMethod, memoPattern, memoRegexPattern;
                bool memoUsedRegex = false;
                const wxString memoPayeeName = getPayeeName(
                    memo, memoUsedRegex, memoPattern,
                    memoConfidence, memoMethod, memoRegexPattern
                );
                if (memoMethod == "Exact" || memoMethod == "Regex") {
                    payeeName         = memoPayeeName;
                    usedRegex         = memoUsedRegex;
                    matchConfidence   = memoConfidence;
                    matchMethod       = memoMethod;
                    matchRegexPattern = memoRegexPattern;
                }
            }

            const bool accepted = matchMethod == "Exact" || matchMethod == "Regex" || (
                matchMethod == "Fuzzy" &&
                useFuzzyMatchingCheckBox_->IsChecked() &&
                matchConfidence >= minFuzzyConfidence
            );
            if (!accepted && autoPayeeCheckBox_->IsChecked()) {
                // There is no exact match, hence the payee does not exist.
                PayeeData new_payee_d = PayeeData();
                new_payee_d.m_name = payeeText;
                PayeeModel::instance().add_data_n(new_payee_d);
                stats.newPayeesCreated++;
                payeeName       = payeeText;
                matchMethod     = "Exact";
                matchConfidence = 100.0;
                usedRegex       = false;
            }
            result.importedPayee = payeeName;
            result.matchMode = matchMethod;
            result.matchConfidence = matchConfidence;

            if (usedRegex && !matchRegexPattern.IsEmpty()) {
                result.matchRegexPattern = matchRegexPattern;
            }

            PayeeData* payee_n = PayeeModel::instance().unsafe_search_cache_n(
                PayeeCol::PAYEENAME(payeeName)
            );
            bool payeeExisted = (payee_n != nullptr);

            bool promptForConfirmation = false;
            if (!payeeExisted && matchMethod != "Exact")
                promptForConfirmation = true;
            else if (matchMethod == "Fuzzy" && (!accepted || promptFuzzyConfirmationCheckBox_->IsChecked()))
                promptForConfirmation = true;

            if (promptForConfirmation) {
                mmPayeeSelectionDialog payeeDlg(this,
                    payeeText, payeeName, fitid, mmDate(date).isoDate(),
                    wxString::Format("%.2f", amount),
                    new_trx_d.m_type.key(),
                    transactionIndex, newTransactions,
                    importStartTime_, matchConfidence, matchMethod, totalTransactions
                );
                if (payeeDlg.ShowModal() == wxID_OK) {
                    payeeName = payeeDlg.GetSelectedPayee();
                    result.importedPayee = payeeName;
                    payee_n = PayeeModel::instance().unsafe_search_cache_n(
                        PayeeCol::PAYEENAME(payeeName)
                    );
                    if (payeeDlg.IsCreateNewPayee() && !payee_n) {
                        PayeeData new_payee_d = PayeeData();
                        new_payee_d.m_name          = payeeName;
                        new_payee_d.m_category_id_n = payeeDlg.GetSelectedCategoryID();
                        PayeeModel::instance().add_data_n(new_payee_d);
                        new_trx_d.m_payee_id_n = new_payee_d.m_id;
                        stats.newPayeesCreated++;
                    }
                    else if (payee_n) {
                        new_trx_d.m_payee_id_n = payee_n->m_id;
                        if (payeeDlg.ShouldUpdatePayeeCategory()) {
                            payee_n->m_category_id_n = payeeDlg.GetSelectedCategoryID();
                            PayeeModel::instance().unsafe_update_data_n(payee_n);
                        }
                    }
                    new_trx_d.m_category_id_n = payeeDlg.GetSelectedCategoryID();
                    const CategoryData* cat_n = CategoryModel::instance().get_idN_data_n(new_trx_d.m_category_id_n);
                    result.category = cat_n ? cat_n->m_name : "Uncategorized";
                    if (payeeDlg.ShouldUpdateRegex() && payee_n) {
                        payee_n->m_pattern = payeeDlg.GetRegexPattern();
                        PayeeModel::instance().unsafe_update_data_n(payee_n);
                        result.regexPattern = payee_n->m_pattern;
                    }
                    stats.manuallyAllocated++;
                    result.imported = true;
                    result.matchMode = "Manual";
                }
                else {
                    stats.skippedManual++;
                    result.imported = false;
                    result.importedPayee = "CANCELED";
                    results.push_back(result);
                    if (payeeDlg.ShouldCancelImport())
                        return false;
                    transactionIndex++;
                    continue;
                }
            }
            else if (matchMethod == "Regex"
                || matchMethod == "Exact"
                || (matchMethod == "Fuzzy" && matchConfidence >= minFuzzyConfidence)
            ) {
                if (payee_n) {
                    new_trx_d.m_payee_id_n = payee_n->m_id;
                    new_trx_d.m_category_id_n = payee_n->m_category_id_n;
                    new_trx_d.m_status = TrxStatus((matchMethod == "Fuzzy" && markFuzzyFollowUp)
                        ? TrxStatus::e_followup
                        : TrxStatus::e_unreconciled
                    );
                    const CategoryData* category = CategoryModel::instance().get_idN_data_n(new_trx_d.m_category_id_n);
                    result.category = category ? category->m_name : "Uncategorized";
                    stats.autoImportedCount++;
                    result.imported = true;
                }
                else {
                    stats.skippedErrors++;
                    result.imported = false;
                    result.importedPayee = "PAYEE ERROR";
                }
            }
            else {
                stats.skippedErrors++;
                result.imported = false;
                result.importedPayee = "PAYEE ERROR";
            }
        }

        if (result.imported) {
            try {
                TrxModel::instance().save_trx_n(new_trx_d);
                importedIds_.insert(new_trx_d.m_id);
                stats.importedTransactions++;
                wxLogDebug("Imported: FITID='%s', Type='%s', Payee='%s', Mode='%s'",
                    fitid, result.transType, result.importedPayee, result.matchMode
                );
            }
            catch (const wxSQLite3Exception& e) {
                wxLogError("Failed to save transaction FITID='%s': %s", fitid, e.GetMessage());
                stats.skippedErrors++;
                result.imported = false;
            }
        }

        results.push_back(result);
        if (result.imported)
          transactionIndex++;
    }

    return true;
}

mmOFXImportSummaryDialog::mmOFXImportSummaryDialog(
    wxWindow* parent,
    const std::vector<OFXImportResult>& results,
    const OFXImportStats& stats,
    const wxArrayString& accountNotes,
    wxLongLong importStartTime
) :
    wxDialog(parent, wxID_ANY,
        _("Import Summary"),
        wxDefaultPosition,
        wxSize(
            wxSystemSettings::GetMetric(wxSYS_SCREEN_X) / 1.75,
            wxSystemSettings::GetMetric(wxSYS_SCREEN_Y) / 2
        ),
        wxCAPTION | wxRESIZE_BORDER | wxCLOSE_BOX
    ),
    autoImportedCount_(stats.autoImportedCount),
    newPayeesCreated_(stats.newPayeesCreated),
    manuallyAllocated_(stats.manuallyAllocated),
    totalTransactions_(stats.totalTransactions),
    importStartTime_(importStartTime),
    scrolledWindow(nullptr)
{
    wxBoxSizer* mainSizer = new wxBoxSizer(wxVERTICAL);

    wxLongLong importEndTime = wxGetUTCTimeMillis();
    wxLongLong elapsedTimeMs = importEndTime - importStartTime_;
    double elapsedTimeSec = elapsedTimeMs.ToDouble() / 1000.0;

    wxStaticText* statsText = new wxStaticText(this, wxID_ANY,
        wxString::Format(_(
            "Import Statistics:\n"
            "- Total Transactions: %1$d\n"
            "- Automatically Imported: %2$d\n"
            "- New Payees Created: %3$d\n"
            "- Manually Allocated to Payees: %4$d\n"
            "- Time Taken: %5$s"
        ),
        totalTransactions_,
        autoImportedCount_,
        newPayeesCreated_,
        manuallyAllocated_,
        FormatTimeTaken(elapsedTimeSec)
    ));
    mainSizer->Add(statsText, 0, wxALL | wxEXPAND, 10);

    wxString notes = wxJoin(accountNotes, '\n', '\0');
    if (stats.skippedDuplicates > 0)
        notes += "\n" + wxString::Format(_("%d skipped because they were already imported"), stats.skippedDuplicates);
    if (stats.skippedErrors > 0)
        notes += "\n" + wxString::Format(_("%d skipped because of errors"), stats.skippedErrors);
    wxStaticText* notesText = new wxStaticText(this, wxID_ANY, "");
    notesText->SetLabelText(notes);
    mainSizer->Add(notesText, 0, wxLEFT | wxRIGHT | wxBOTTOM | wxEXPAND, 10);

    scrolledWindow = new wxScrolledWindow(this, wxID_ANY,
        wxDefaultPosition, wxDefaultSize,
        wxVSCROLL
    );
    scrolledWindow->SetScrollRate(0, 10);

    wxGrid* grid = new wxGrid(scrolledWindow, wxID_ANY);
    grid->CreateGrid(0, 10);
    grid->SetColLabelValue(0, _("FITID"));
    grid->SetColLabelValue(1, _("Date"));
    grid->SetColLabelValue(2, _("Amount"));
    grid->SetColLabelValue(3, _("OFX Payee"));
    grid->SetColLabelValue(4, _("Imported Payee"));
    grid->SetColLabelValue(5, _("Match Mode"));
    grid->SetColLabelValue(6, _("Match Pattern/Confidence")); // Renamed from "Regex Pattern"
    grid->SetColLabelValue(7, _("Category"));
    grid->SetColLabelValue(8, _("Transaction Type"));
    grid->SetColLabelValue(9, _("Account"));

/* We can sort results by uncommenting this block, and changing results
   in the below for loop to sortedResults

    // Create a copy of results to sort
    std::vector<OFXImportResult> sortedResults = results;

    for (const auto& result : sortedResults)
    // Sort by date in descending order
    std::sort(sortedResults.begin(), sortedResults.end(),
        [](const OFXImportResult& a, const OFXImportResult& b) {
            // Assumes date is YYYYMMDD, which sorts lexicographically
            return a.date > b.date;
        }
    );
*/

    int row = 0;
    for (const auto& result : results) {
        grid->AppendRows(1);

        grid->SetCellValue(row, 0, result.fitid);
        grid->SetCellValue(row, 1, result.date);
        grid->SetCellValue(row, 2, result.amount);
        grid->SetCellValue(row, 3, result.ofxPayee);
        grid->SetCellValue(row, 4, result.importedPayee);
        grid->SetCellValue(row, 5, result.matchMode);

        // Set Match Pattern/Confidence based on match mode
        if (result.matchMode == "Regex" && !result.matchRegexPattern.IsEmpty()) {
            grid->SetCellValue(row, 6, wxString::Format("%s", result.matchRegexPattern));
        }
        else if (result.matchMode == "Fuzzy" && result.matchConfidence > 0.0) {
            grid->SetCellValue(row, 6, wxString::Format("Fuzzy: %.0f%%", result.matchConfidence));
        }
        else {
        //    grid->SetCellValue(row, 6, result.matchMode); // Exact, Manual, or other
        }

        grid->SetCellValue(row, 7, result.category);
        grid->SetCellValue(row, 8, result.transType);
        grid->SetCellValue(row, 9, result.account);

        if (!result.imported) {
            for (int col = 0; col < 10; col++) {
                grid->SetCellBackgroundColour(row, col, *wxLIGHT_GREY);
            }
        }
        row++;
    }

    grid->AutoSizeRows(true);
    grid->AutoSizeColumns();
    grid->EnableEditing(false);

    wxBoxSizer* scrolledSizer = new wxBoxSizer(wxVERTICAL);
    scrolledSizer->Add(grid, 1, wxEXPAND);
    scrolledWindow->SetSizer(scrolledSizer);

    mainSizer->Add(scrolledWindow, 1, wxALL | wxEXPAND, 5);

    wxButton* okButton = new wxButton(this, wxID_OK, _("&OK"));
    mainSizer->Add(okButton, 0, wxALIGN_CENTER | wxALL, 5);

    SetSizer(mainSizer);
    SetSize(
        wxSystemSettings::GetMetric(wxSYS_SCREEN_X) / 1.75,
        wxSystemSettings::GetMetric(wxSYS_SCREEN_Y) / 2
    );

    grid->Fit();
    int gridHeight = grid->GetColLabelSize();
    for (int i = 0; i < grid->GetNumberRows(); ++i) {
        gridHeight += grid->GetRowSize(i);
    }
    wxSize gridSize = grid->GetSize();
    int gridWidth = gridSize.GetWidth();
    scrolledWindow->SetVirtualSize(gridWidth, gridHeight);
    scrolledWindow->FitInside();
    scrolledWindow->ShowScrollbars(wxSHOW_SB_NEVER, wxSHOW_SB_ALWAYS);
    Layout();

    scrolledWindow->Bind(wxEVT_MOUSEWHEEL,
        [this](wxMouseEvent& event) {
            int delta = event.GetWheelDelta();
            int rotation = event.GetWheelRotation();
            int lines = rotation / delta;
            int scrollPos = scrolledWindow->GetScrollPos(wxVERTICAL);
            scrolledWindow->Scroll(-1, scrollPos - lines);
            event.Skip();
        }
    );

    grid->Bind(wxEVT_MOUSEWHEEL, &mmOFXImportSummaryDialog::OnGridMouseWheel, this);
}

void mmOFXImportSummaryDialog::OnGridMouseWheel(wxMouseEvent& event)
{
    scrolledWindow->GetEventHandler()->ProcessEvent(event);
}

void mmOFXImportSummaryDialog::OnOK(wxCommandEvent& /*event*/)
{
    EndModal(wxID_OK);
}

wxString mmOFXImportSummaryDialog::FormatTimeTaken(double seconds) const
{
    int hours = static_cast<int>(seconds / 3600);            // Total hours
    int remainingSeconds = static_cast<int>(seconds) % 3600; // Seconds after hours
    int minutes = remainingSeconds / 60;                     // Minutes from remaining seconds
    int secs = remainingSeconds % 60;                        // Seconds after minutes

    wxString result;
    if (hours > 0) {
        result += wxString::Format(_("%d hours"), hours);
    }
    // Show minutes if there are hours, even if minutes is 0
    if (minutes > 0 || hours > 0) {
        if (!result.IsEmpty())
            result += " ";
        result += wxString::Format(_("%d minutes"), minutes);
    }
    // Show seconds if there are hours or minutes, even if seconds is 0
    if (secs > 0 || minutes > 0 || hours > 0) {
        if (!result.IsEmpty())
            result += " ";
        result += wxString::Format(_("%d seconds"), secs);
    }
    // If all components are 0, show 0sec
    if (result.IsEmpty()) {
        result = wxString::Format(_("0 sec"));
    }
    return result;
}
