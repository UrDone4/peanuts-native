package dev.peanuts.app;

import java.util.HashMap;
import java.util.Map;

/** SavePick: a start finds the save folder picked on the game's card, also for a program of a collection whose save is the application's */
public final class SavePickJvmTest {
    private static void eq(Object want, Object got, String what) {
        if (want == null ? got != null : !want.equals(got)) throw new AssertionError(what + ": want " + want + ", got " + got);
    }

    public static void main(String[] args) {
        Map<String, String> prefs = new HashMap<>();
        // Super Mario Sunshine: the card is the program (…002), the save the application's (…000); Folders wrote the card's key
        prefs.put("save_010049900F546002", "/storage/emulated/0/PeanutsNative/smoke-save");
        eq("/storage/emulated/0/PeanutsNative/smoke-save", SavePick.picked(prefs::get, "010049900F546002", "010049900F546000"), "program card's pick");
        // a game whose card and save share an ID
        prefs.put("save_0100535012974000", "/x/hades");
        eq("/x/hades", SavePick.picked(prefs::get, "0100535012974000", "0100535012974000"), "single program");
        // no pick: the default save
        eq(null, SavePick.picked(prefs::get, "010099C022B96000", "010099C022B96000"), "no pick");
        // a pick kept under the application's ID only is still read; the card's wins over it
        prefs.clear();
        prefs.put("save_010049900F546000", "/x/app");
        eq("/x/app", SavePick.picked(prefs::get, "010049900F546002", "010049900F546000"), "application's pick");
        prefs.put("save_010049900F546002", "/x/card");
        eq("/x/card", SavePick.picked(prefs::get, "010049900F546002", "010049900F546000"), "card's pick wins");
        eq("save_010049900F546002", SavePick.key("010049900F546002"), "key");
        System.out.println("ok");
    }
}
