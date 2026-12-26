package org.thimsy.androidgames;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Map;
import java.util.Set;

/** Host checks of GameFiles (tests/unit/test_android_games.py runs it in an empty folder it gives). */
public final class GameFilesCheck {
    private static File dir;
    private static Map<String, String> games;    // what the package manager says: the games, and their labels
    private static Set<String> installed;        // every installed app
    private static Set<String> seen;             // what the helper keeps from one sync to the next

    public static void main(String[] args) throws IOException {
        for (Check c : new Check[] {
                GameFilesCheck::listsAGameOnce, GameFilesCheck::anUninstalledGameGoes,
                GameFilesCheck::aDisabledGameStays, GameFilesCheck::anAppAddedByHandStays,
                GameFilesCheck::aFileOfAnAppNeverHereStays, GameFilesCheck::theFirstSyncAfterAnUpdateDeletesNothing,
                GameFilesCheck::aFileThatCannotBeReadAddsNothing, GameFilesCheck::aFolderThatCannotBeReadAddsNothing,
                GameFilesCheck::whatAPowerCutLeftIsFilledAgain, GameFilesCheck::aTakenNameGetsANumber,
                GameFilesCheck::aDotNameIsRenamed, GameFilesCheck::readsWhatAPersonWrites,
                GameFilesCheck::namesAFile}) {
            dir = Files.createTempDirectory(new File(args[0]).toPath(), "c").toFile();
            games = new HashMap<>();
            installed = new HashSet<>();
            seen = new HashSet<>();
            c.run();
        }
        System.out.println("GameFilesCheck: all passed");
    }

    private interface Check { void run() throws IOException; }

    private static void listsAGameOnce() throws IOException {
        install("com.a", "Alpha");
        GameFiles.Result done = sync();
        check(done.complete && done.added == 1 && done.problems.isEmpty(), "added");
        check(text("Alpha.app").equals("com.a\n"), "its file holds the package");
        check(done.names.equals(Collections.singletonMap("Alpha", "com.a")), "and its icon is asked for");
        games.put("com.a", "Alpha: Remastered");
        check(sync().added == 0 && files("Alpha.app"), "a new label keeps the file's name");
    }

    private static void anUninstalledGameGoes() throws IOException {
        install("com.a", "Alpha");
        install("com.b", "Beta");
        sync();
        games.remove("com.a");
        installed.remove("com.a");
        check(sync().names.keySet().equals(Collections.singleton("Beta")), "its icon goes");
        check(files("Beta.app") && seen.equals(Collections.singleton("com.b")), "its file went");
    }

    private static void aDisabledGameStays() throws IOException {
        install("com.a", "Alpha");
        sync();
        games.remove("com.a");   // disabled in Settings: installed, but without a launcher activity
        check(sync().names.containsKey("Alpha") && files("Alpha.app"), "kept, with its icon");
        games.put("com.a", "Alpha");
        check(sync().added == 0 && files("Alpha.app"), "enabled again: the same file");
    }

    private static void anAppAddedByHandStays() throws IOException {
        write("Video.app", "com.video\n");   // Nano's Add to Android Games
        installed.add("com.video");
        check(sync().names.containsKey("Video") && files("Video.app"), "an app that is no game");
        installed.remove("com.video");
        sync();
        check(files(), "until it is uninstalled");
    }

    private static void aFileOfAnAppNeverHereStays() throws IOException {
        write("Alpha.app", "com.a\n");   // ROMs copied back from a backup before the apps are installed
        check(!sync().names.containsKey("Alpha") && !sync().names.containsKey("Alpha"), "no icon to save");
        check(files("Alpha.app"), "kept");
        install("com.a", "Alpha");
        check(sync().added == 0 && files("Alpha.app"), "and it is the game's file once that is installed");
    }

    private static void theFirstSyncAfterAnUpdateDeletesNothing() throws IOException {
        write("Alpha.app", "com.a\n");   // the helper before this one kept no list of what it had seen
        installed.add("com.a");
        sync();
        check(seen.equals(Collections.singleton("com.a")), "it only takes note");
        installed.clear();
        sync();
        check(files(), "from then on an uninstalled app's file goes");
    }

    private static void aFileThatCannotBeReadAddsNothing() throws IOException {
        install("com.a", "Alpha");
        seen.add("com.gone");
        Files.createSymbolicLink(new File(dir, "X.app").toPath(), new File(dir, "nowhere").toPath());
        GameFiles.Result done = sync();
        check(!done.complete && done.added == 0 && files("X.app"), "it may be that game's");
        check(seen.contains("com.gone"), "what was seen is not forgotten");
    }

    private static void aFolderThatCannotBeReadAddsNothing() throws IOException {
        install("com.a", "Alpha");
        dir = new File(dir, "not mounted");
        check(!sync().complete && !dir.exists(), "nothing made");
    }

    private static void whatAPowerCutLeftIsFilledAgain() throws IOException {
        install("com.a", "Alpha");
        write("Alpha.app", "");
        check(sync().added == 1 && files("Alpha.app") && text("Alpha.app").equals("com.a\n"),
              "under its own name, which favourites are kept by");
    }

    private static void aTakenNameGetsANumber() throws IOException {
        install("com.a", "Alpha");
        write("Alpha.app", "com.mine\n");
        check(new File(dir, "Alpha (2).app").mkdir(), "a folder");
        sync();
        check(files("Alpha (2).app", "Alpha (3).app", "Alpha.app"), "the next free one");
        check(text("Alpha.app").equals("com.mine\n") && text("Alpha (3).app").equals("com.a\n"), "nothing overwritten");
    }

    private static void aDotNameIsRenamed() throws IOException {
        install("com.a", ".hack");
        write(".hack.app", "com.a\n");
        check(sync().names.containsKey("hack") && files("hack.app"), "Nano skips dot files");
    }

    private static void readsWhatAPersonWrites() throws IOException {
        for (String line : new String[] {"com.a", " com.a \r\n", "\uFEFFcom.a\r\n", "com.a/.Main\n", "com.a\nmore\n"}) {
            write("Mine.app", line);
            check("com.a".equals(GameFiles.packageOf(new File(dir, "Mine.app"))), "the package of " + line);
        }
        install("com.a", "Alpha");
        check(sync().added == 0 && files("Mine.app"), "not listed a second time");
    }

    private static void namesAFile() {
        check(GameFiles.fileName("Dungeons & Dragons: v1.5").equals("Dungeons & Dragons v1.5"), "no colon");
        check(GameFiles.fileName(" a/b\n\tc? ").equals("a b c"), "one space for what a name can't hold");
        check(GameFiles.fileName("...hack").equals("hack"), "no leading dot");
        check(GameFiles.fileName("???").equals("Game"), "never empty");
    }

    private static void install(String pkg, String label) {
        installed.add(pkg);
        games.put(pkg, label);
    }

    private static GameFiles.Result sync() {
        GameFiles.Result done = new GameFiles(dir).sync(games, seen, installed::contains);
        seen = done.seen;
        return done;
    }

    private static boolean files(String... names) {
        String[] there = dir.list();
        Arrays.sort(there);
        return Arrays.equals(there, names);
    }

    private static String text(String name) throws IOException {
        return new String(Files.readAllBytes(new File(dir, name).toPath()), StandardCharsets.UTF_8);
    }

    private static void write(String name, String text) throws IOException {
        Files.write(new File(dir, name).toPath(), text.getBytes(StandardCharsets.UTF_8));
    }

    private static void check(boolean ok, String what) {
        if (!ok) throw new AssertionError(what);
    }
}
