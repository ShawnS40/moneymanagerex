"""Import the sample files in the running app on Windows, and check the database.

Usage: python import_test.py <path to mmex.exe> <repository> <output folder>
Requires pywinauto and Pillow. The database and settings are created from scratch.
With "--prepare-only", only create them (this works on every platform).
With "--sample-data", add an account and transactions which are visible on the dashboard.
"""

import pathlib
import sqlite3
import sys
import time

DB_VERSION = 21


def prepare(repo, out):
    out.mkdir(parents=True, exist_ok=True)
    db_path, ini_path = out / "test.mmb", out / "mmexini.db3"
    for path in (db_path, ini_path):
        path.unlink(missing_ok=True)

    db = sqlite3.connect(db_path)
    db.executescript((repo / "database" / "tables.sql").read_text(encoding="utf-8").replace("_tr_", ""))
    db.execute("delete from INFOTABLE_V1")
    cad, = db.execute("select CURRENCYID from CURRENCYFORMATS_V1 where CURRENCY_SYMBOL='CAD'").fetchone()
    info = {"DATAVERSION": "3", "DATEFORMAT": "%Y-%m-%d", "BASECURRENCYID": str(cad), "ISUSED": "FALSE"}
    db.executemany("insert into INFOTABLE_V1(INFONAME, INFOVALUE) values(?, ?)", info.items())
    db.execute(f"pragma user_version={DB_VERSION}")
    db.commit()
    db.close()

    ini = sqlite3.connect(ini_path)
    ini.executescript(
        "CREATE TABLE SETTING_V1(SETTINGID integer not null primary key,"
        " SETTINGNAME TEXT COLLATE NOCASE NOT NULL UNIQUE, SETTINGVALUE TEXT);"
    )
    settings = {"UUID": "test", "UID": "test", "SENDUSAGESTATS": "FALSE", "SHOWBEGINAPP": "FALSE"}
    ini.executemany("insert into SETTING_V1(SETTINGNAME, SETTINGVALUE) values(?, ?)", settings.items())
    ini.commit()
    ini.close()
    return db_path, ini_path


def add_sample_data(db_path, ini_path):
    # Large text, so that it can be recognised in a screenshot of a small screen
    ini = sqlite3.connect(ini_path)
    ini.execute("insert into SETTING_V1(SETTINGNAME, SETTINGVALUE) values('HTMLSCALE', '130')")
    ini.commit()
    ini.close()

    db = sqlite3.connect(db_path)
    cad, = db.execute("select CURRENCYID from CURRENCYFORMATS_V1 where CURRENCY_SYMBOL='CAD'").fetchone()
    db.execute(
        "insert into ACCOUNTLIST_V1(ACCOUNTID, ACCOUNTNAME, ACCOUNTTYPE, STATUS, INITIALBAL, INITIALDATE,"
        " FAVORITEACCT, CURRENCYID) values(1, 'Sample <i>One</i> M&M', 'Checking', 'Open', 1000, '2020-01-01',"
        " 'TRUE', ?)", (cad,))
    db.execute("insert into PAYEE_V1(PAYEEID, PAYEENAME, ACTIVE) values(1, 'Sample Payee', 1)")
    category, = db.execute("select min(CATEGID) from CATEGORY_V1").fetchone()
    for code, amount in (("Deposit", 300), ("Withdrawal", 100)):
        db.execute(
            "insert into CHECKINGACCOUNT_V1(ACCOUNTID, TOACCOUNTID, PAYEEID, TRANSCODE, TRANSAMOUNT, STATUS,"
            " CATEGID, TRANSDATE, FOLLOWUPID, TOTRANSAMOUNT, DELETEDTIME)"
            " values(1, -1, 1, ?, ?, '', ?, strftime('%Y-%m-%dT00:00:00', 'now', 'localtime'), -1, ?, '')",
            (code, amount, category, amount))
    db.commit()
    db.close()


def run(exe, repo, out, db_path, ini_path):
    from PIL import ImageGrab
    from pywinauto import Application

    shots = 0

    def shot(name):
        nonlocal shots
        shots += 1
        ImageGrab.grab().save(out / f"{shots:02d}-{name}.png")

    app = Application(backend="win32").start(f'"{exe}" -s -i "{ini_path}" "{db_path}"')
    try:
        main = app.window(title_re=r".*test\.mmb.*")
        main.wait("visible enabled", timeout=60)
        time.sleep(3)
        shot("start")

        def import_file(name):
            menu = main.menu()
            item = next(i for m in menu.items() if "File" in m.text()
                        for s in m.sub_menu().items() if "Import" in s.text()
                        for i in s.sub_menu().items() if "QBO" in i.text())
            main.post_message(0x0111, item.item_id())  # WM_COMMAND
            dialog = app.window(title_re="Import OFX, QFX or QBO.*")
            dialog.wait("visible enabled", timeout=20)
            chooser = app.window(title_re="Choose OFX.*")
            for _ in range(5):
                # Windows ignores a click if the dialog is not active.
                dialog.set_focus()
                dialog.child_window(title_re=".*Browse.*", class_name="Button").click()
                if chooser.exists(timeout=5):
                    break
            chooser.wait("visible enabled", timeout=20)
            # 1148 is the file name in the standard dialog of Windows
            edit = chooser.child_window(control_id=1148, class_name="Edit")
            edit.set_edit_text(str(repo / "tests" / "data" / name))
            time.sleep(1)
            chooser.set_focus()
            edit.type_keys("{END}{ENTER}")
            chooser.wait_not("visible", timeout=20)
            time.sleep(1)
            shot(name)
            dialog.child_window(title_re="&?Import", class_name="Button").click()
            summary = app.window(title="Import Summary")
            summary.wait("visible enabled", timeout=30)
            time.sleep(1)
            shot(name + "-summary")
            summary.child_window(title_re="&?OK", class_name="Button").click()
            summary.wait_not("visible", timeout=20)
            time.sleep(2)

        import_file("bank-two-accounts.qbo")
        import_file("credit-card.qfx")
        import_file("credit-card-positive.qbo")
        import_file("bank-two-accounts.qbo")  # everything is a duplicate
        shot("end")
    except Exception:
        shot("failure")
        for window in app.windows():
            if window.is_visible():
                print("WINDOW", repr(window.window_text()), window.class_name())
                for child in window.descendants():
                    print("   ", child.control_id(), child.class_name(), repr(child.window_text()[:100]))
        raise
    finally:
        app.kill()


def check(db_path):
    db = sqlite3.connect(db_path)
    accounts = db.execute(
        "select ACCOUNTNAME, ACCOUNTTYPE, ACCOUNTNUM, HELDAT, CURRENCY_SYMBOL, round(INITIALBAL, 2),"
        " (select count(*) from CHECKINGACCOUNT_V1 t where t.ACCOUNTID = a.ACCOUNTID)"
        " from ACCOUNTLIST_V1 a join CURRENCYFORMATS_V1 using(CURRENCYID) order by ACCOUNTNUM"
    ).fetchall()
    for account in accounts:
        print(account)
    assert accounts == [
        ("RBC Royal Bank Checking 1111", "Checking", "01234-5551111", "RBC Royal Bank", "CAD", 1000.0, 3),
        ("RBC Royal Bank Savings 2222", "Checking", "01234-5552222", "RBC Royal Bank", "USD", 100.0, 1),
        ("Example Card Co Credit Card 9876", "Credit Card", "4500 0000 0000 9876", "Example Card Co", "CAD", -100.0, 4),
        ("Example Plus Card Credit Card 5432", "Credit Card", "4500000000005432", "Example Plus Card", "CAD", -200.0, 2),
    ]
    payees = [name for name, in db.execute("select PAYEENAME from PAYEE_V1")]
    assert "CAF\u00c9 M&M" in payees, payees
    print("import test passed")


if __name__ == "__main__":
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    exe_path, repo_path, out_path = (pathlib.Path(a).resolve() for a in args)
    paths = prepare(repo_path, out_path)
    if "--sample-data" in sys.argv:
        add_sample_data(*paths)
    if "--prepare-only" not in sys.argv:
        run(exe_path, repo_path, out_path, *paths)
        check(paths[0])
