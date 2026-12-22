UNDERTALE DOS 6.47
==================

  PLAY    Standard build for a 386DX or better with at least 8 MB.
  PLAY4   Experimental build for 4 MB with disk paging. The programs are
          UT4FPU.EXE (387 or better) and UT4NOFPU.EXE (software math).
          Both launchers use the same game data and saves.

On a 386 without a 387, use PLAY NOFPU or PLAY4 NOFPU. For extra speed
on 4 MB, try PLAY4 NOFPU -nosound. On a 486DX, try PLAY4 -nosound.
PLAY4 selects 320x200 VGA, reduced scenery, 11025 Hz audio, faster text
and the 386 Flowey preset. To use your own settings on 4 MB, start the
appropriate UT4 program directly. Add -setup to open its settings menu.
Allow several MB of free space on a writable disk for CWSDPMI.SWP.
There can be pauses when entering a room or loading new graphics.

This folder holds an experimental, faster build of the runtime.  It plays
exactly the same game - frames, sound and saves were checked identical to
the regular build, with deliberate exceptions: small text (below), the
door and collision fix of version 6.14 and the filtered sound effects of
6.15 (what you hear, not when).
What differs:

  * Two versions of the program:
      UNDERTAL.EXE  for a PC with a math co-processor: a 386 with a 387,
                    any 486DX/DX2/DX4, or a Pentium.
      UTNOFPU.EXE   for a 386 (or 486SX) WITHOUT a co-processor, like most
                    real 386s: all floating-point maths is done in software.
                    Slower, but it runs.
    Start the game with PLAY: it asks which one to run.  PLAY 387 and
    PLAY NOFPU skip the question.  If UNDERTAL.EXE finds no co-processor it
    says so and PLAY starts UTNOFPU.EXE instead.  SETUP does the same for
    the settings menu.
  * Runs on a 386DX-33/40 with 8 MB of RAM (16 MB makes battles smoother).
    On a 486 or Pentium it is simply faster.
  * Version 6.47 uses the same five verified data files as 6.46.
    GFX.DAT, SFX.DAT, MUSIC.DAT, CREDITS.TXT, saves and UNDERTAL.CFG are
    the same as in the regular build, and both versions here share them.
  * Game code is read from GAME.DAT when it is first needed: a few small
    disk reads when you enter a room.
  * Battle text in fonts made for 320x240.  Battles are 640x480 screens;
    on a 386 they are drawn at 320x240, where their small text (the
    speech bubbles of Flowey, Toriel, Papyrus, sans, Undyne, Mettaton,
    Asgore, Asriel and the monsters, and the name / LV / HP line) came
    out only 4-6 pixels tall.  In battles that text is now drawn in small
    pixel fonts designed for that size, at the places the game puts each
    letter: every character readable, Papyrus still in capitals, sans
    still in lowercase.  It costs nothing: battles draw a little faster
    than with the old reduced text.  F1 -> Battle text chooses:
      Low-res font   (default) the fonts above, the screen stays 320x240
      Sharp 640x480  the screen switches to 640x480 in battles and the
                     text is redrawn at full size: about a quarter more
                     time per battle frame, needs SVGA 640x480
      Reduced        the text shrunk from 640x480, as before
    It is kept for the next start (LAST.CFG; "Defaults: Save these" puts
    it in UNDERTAL.CFG) as battletext=font, sharp or reduced (the old sharptext= line is no longer read).  Command
    line: -btext font, -btext sharp, -btext reduced; -nosharp is the same
    as -btext reduced.  The battle box text was already exact and is
    unchanged, so are the menus and the damage numbers.  The dates and
    the credits game, 640x480 screens that are not battles, get the
    same fonts.  These are the only places where the picture differs
    from the regular build; -thintext gives the regular build's look.
  * 320x200 video modes, for slow PCs and slow (ISA) video cards.  The
    game's picture is 320x240; these modes show 200 of its rows, so a
    frame sends up to a sixth fewer bytes to the card, and while you walk
    around the 40 rows that are not shown are not drawn either.  The game
    itself sees nothing of this (it plays exactly the same).
    How the 200 rows are chosen:
      - walking around: the screen shows a 200-row window of the room
        around you.  It only moves when you get near its top or bottom,
        so most of the time it stands still;
      - message boxes and menus stay at the top or the bottom edge of the
        screen, where they belong, and while one is open the screen shows
        the room as the 320x240 screen would, less 40 rows on the other
        side; the STAT page and the box storage need more than 200 rows
        and are squeezed a little (9 and 25 rows) while they are open;
      - screens that do not scroll (intro, game over, credits, Alphys's
        date) show the 200 rows that hold their picture; when the
        picture needs more (title screen, settings, shops, Papyrus's
        date after its first full-screen flash) the screen is squeezed
        into 200 rows;
      - battles are squeezed: the monsters and the battle box lose about
        one row in seven, the HP line and the FIGHT/ACT/ITEM/MERCY buttons
        keep all their rows (only the empty rows between them go).
    Text is never cut or squeezed: in a squeezed screen every line of
    text keeps its full height and only the gaps between lines get
    smaller (the battle box's lines are 13-14 rows apart instead of 16,
    the lines of a speech bubble 9 instead of 10; Mettaton's, 9 apart
    already, stay so).  This holds for all three kinds of battle text.
    The modes (F1 -> Video, SETUP, video= in UNDERTAL.CFG, -mode M):
      VGA 320x200        mode 13h (video=13h, -13h).  Every VGA card.  One
                         copy of the changed lines: while the picture
                         scrolls (walking, in most rooms) that is nearly
                         the whole screen every frame - on a 386 with an
                         ISA card ~13 ms a frame.  It has one page: with
                         vsync on, each frame waits for the retrace (up to
                         14 ms) and scrolling can still tear on a slow
                         card.
      VGA 320x200 paged  "mode Y" (video=modey): 13h unchained into four
                         planes like mode X.  When the picture scrolls,
                         the card is told to show it from another place
                         and only the strip that came into view is
                         written; while it stands still (room changes,
                         dialogue, battles) only what changed is written,
                         as in 13h.  On a 386DX-40 + ISA card: room
                         changes as fast as 13h, the rest faster (the new
                         game: 7.6 ms a frame of copying against 11.1).
                         A scrolling picture goes through a second page,
                         so it never shows half moved; with vsync on the
                         pages flip and it never tears.
      SVGA 320x200       a VESA 320x200 mode (video=vesa200), where the
                         card's VESA BIOS offers one: a linear copy like
                         13h, and two pages for vsync.  Not every BIOS has
                         it; otherwise mode 13h is used.
      320x200            (video=320x200, -320x200) picks one for you: mode
                         13h; with vsync on, SVGA 320x200 if the card has
                         it, else the paged VGA mode.
    The automatic video mode (video=auto, the default) uses them too: on
    a 386 or 486 (the 386 and 486 quality settings) it picks SVGA
    320x240 as before when the card's VESA BIOS has that mode, and
    320x200 (the line above) when it has not - where it used to pick VGA
    320x240 (mode X), which sends the picture in four plane passes: on a
    386 with an ISA card the picture now goes out in about half the
    time.  A mode chosen in SETUP, in UNDERTAL.CFG, on the command line
    or with F1 is always used as chosen; VGA 320x240 can still be picked
    there.
    With F1 -> Battle text "Sharp 640x480" a battle still switches to
    640x480 and back; with the low-res font or the reduced text, battles
    stay at 320x200.
    On a 4:3 monitor these modes stretch the 200 rows over the whole
    height, so the picture looks a little taller than in the 320x240
    modes (each pixel 1.2 times as tall as wide) - the price of 200
    lines.  They refresh at 70 Hz, where a 30 frames-a-second game shows
    its frames for 2 or 3 refreshes in turn.  hz200=60 in UNDERTAL.CFG
    (SETUP: "320x200 VGA", or -hz200 60) gives the two VGA modes the
    60 Hz timing of 320x240: the picture keeps its true proportions with
    a black band above and below it, and every frame stays up for two
    refreshes.  This is a tweaked mode (like mode X); if a monitor shows
    it badly, go back to 70 Hz.
  * Two 16-colour video modes, for the look of the older cards (F1 ->
    Video, SETUP, video= in UNDERTAL.CFG, -mode M):
      EGA 320x200        BIOS mode 0Dh (video=ega, -mode ega): the
                         low-res EGA mode a CGA monitor could show - the
                         16 EGA colours (black, blue, green, cyan, red,
                         magenta, brown, light grey and their bright
                         versions).  The 200 rows as in the 320x200 modes
                         above.  It scrolls like mode Y: the card's start
                         address follows the picture and only what
                         changed is sent, into the page not shown (two
                         pages: the picture is always whole, with or
                         without vsync).  Needs a VGA or an EGA card with
                         256 KB; an EGA with less gets the plain copy.
      VGA 640x480 16 col BIOS mode 12h (video=vga16, -mode vga16): 16
                         colours of its own, picked for each scene (a
                         VGA's DAC can show any 16 of 262144 colours), so
                         it looks close to the 256-colour modes; new ones
                         are picked when the scene changes (a new room, a
                         fade).  What is drawn at 640x480 is up to the
                         quality setting: "486 full" draws battles and
                         the other 640x480 screens at 640x480 and shows
                         the rooms (320x240 pixel art) drawn at 320x240
                         and doubled; "Pentium (all 640x480)" draws
                         everything at 640x480; the two lower settings
                         show the whole 320x240 picture doubled.  A
                         doubled picture scrolls like mode Y too (each row
                         scanned twice by the card, so two pages fit);
                         640x480 pictures and sharp battle text use one
                         page, so vsync waits for the retrace there.
    EGA: the game's 256 colours become the nearest of the 16, plain (a
    clearly coloured shade only among the EGA colours of a similar hue, so
    wood stays brown); only the strong oranges and golds the EGA lacks - 5
    of the 256 colours - show as a pattern of two colours.  VGA 640x480:
    each colour becomes the nearest of the scene's 16 (a scene with 16
    colours or fewer is shown exactly).
    Measured on the PCem rig, 386DX-40, the time a frame takes to send the
    picture to the card in Snowdin / Waterfall / the Ruins: EGA on an
    ET4000 8 / 12 / 5 ms (was 33 / 17 / 26 before it scrolled), on an IBM
    EGA card 9 / 14 / 7 ms (was 43 / 20 / 34); VGA 640x480 16 colours on
    an ET4000 12 / 21 / 10 ms (was 101 / 29 / 74), on a 486DX2-66 with a
    VLB card 7 ms in Snowdin (was 28).
    EGA and VGA's 16-colour modes keep memory the same way - four bit
    planes, one bit of each pixel in each - so they differ in what the
    card can do with it: VGA has the memory and timing for 640x480, and
    its 16 colours pass through its 256-colour DAC (any 16: VGA 640x480
    picks its own), where an EGA in 200-line mode shows the 16 above and
    nothing else.
  * Faster True Lab, dialogue and settings screen, with the same picture
    and the same game: the fog of the True Lab rooms, the amalgamates'
    bullet swarms, every dialogue box's letter-by-letter drawing and the
    falling leaves of the settings screen cost a half to a third of what
    they did (rotated sprites are drawn by an integer walk, translucent
    full-screen sprites through lookup tables, and the busiest scripts
    run as built-in code).  Nothing to set.
  * The last Flowey fight (Photoshop Flowey) on a 386.  On the 386 and 486
    quality settings, which draw battles at 320x240, the fight is drawn
    with a simpler picture, and the game puts the speed of the fight
    before the number of pictures it shows:
      - every rotated or scaled part (the pipe rings, the eyes, the body,
        the vines, the arms) is drawn from a copy that was turned and
        scaled once and is then reused.  Angles are rounded to 1/8 to 1
        degree and sizes to about a pixel, so an edge can sit a pixel off
        and the body's "breathing" moves in small steps; the TV's flicker
        changes size in small steps; the side stalks change their picture
        only every eighth frame;
      - Flowey's big body is drawn anew only every third picture and
        shown again in between, so it moves less smoothly than the
        bullets;
      - when the PC cannot keep up, up to 9 pictures in a row are left out
        (at least one in ten is drawn), so that the fight keeps its pace;
      - this one fight has no sharp 640x480 text, and while the screen is
        dark in the soul segments, what the darkness hides is not drawn.
    Everything you have to dodge is drawn at its true place, and the game
    itself (attacks, timing, HP, random numbers) is exactly the same as
    with the exact picture.
    On 386DX-40 timing (with / without a 387) the fight runs at 15 / 14
    game steps a second at its start (it was 5 / 4), 14 / 12.5 with the
    glove soul, 19 / 17 with the shoe soul, 28 / 24 with the book soul,
    28 / 22.5 with the pan soul, 30 / 27 with the gun soul and 18 / 15 in
    the final part (it was 6.7 / 5.5); full speed is 30.  The pictures
    shown are then 1.3 to 4 a second.  A fast 486 or a Pentium gets close
    to full speed and shows more pictures.
    F1 -> Slow PC options -> "Flowey fight: Exact" (kept for the next start),
    floweyfast=off
    in UNDERTAL.CFG or -exactflowey give the exact picture back.
  * When loading takes longer than the sound buffer lasts (slow room
    changes on a 386), the sound pauses instead of repeating a stretch.
  * Slow (ISA) video cards: at start-up the program times a write to the
    card against memory.  If the card is much slower, only the changed
    part of each changed line is sent to it - in a battle about a tenth of
    the bytes.  The mode name then ends in "ISA".  -isa / -noisa force it
    on or off.  DOSBox and fast VLB/PCI cards keep the plain copy.

  * Version 6.13 (2026-11-28):
      - A quick key tap is no longer lost when the game runs slowly: the
        menu, the inventory, chests and dialogue answer every press.  A
        tap shorter than a game step still counts, and quick taps one
        after another each count (up to one a game step).
      - The snow puzzle north of Snowdin (the field of snow you walk
        through and push) is drawn 3 to 4 times faster, with the exact
        picture as before.  On 386DX-40 timing, while you push the snow:
        230 ms a frame with a 387 (was 760), 440 without one (was 1890).
        Standing or walking beside it: about 17 ms.
      - Options for slow PCs, all off unless you choose them: F1 -> "Slow
        PC options" (the second page of the menu), SETUP, or
        UNDERTAL.CFG.  None of them changes the game itself (what happens,
        your choices, the random numbers, the saves); they change the
        picture or the pace of the text:
          Flowey fight   (moved here from the first page, unchanged)
          Snow puzzle    Exact (default) / Simple: the snow puzzle's dots
                         are drawn as one round dot each at the nearest
                         whole pixel, nearly the same look.  While you
                         push the snow on a 386DX-40: 68 ms a frame
                         with a 387, 96 without.
                         snow=exact|simple, -snowlite
          Shaky text     Shaking (default) / Still in battles / Still:
                         letters that shake are drawn still.
                         stilltext=off|battles|all, -stilltext 0|1|2
          Typing         Normal (default) / Fast (two letters at a time) /
                         Instant (a whole page at once, until a pause or
                         the end of the page; the typing sound plays once
                         a tick as before).  This changes how quickly the
                         text appears, so the dialogue and the scenes that
                         wait for it go faster.
                         typing=normal|fast|instant, -fasttext 0|1|2

  * Version 6.14 (2026-11-28):
      - Walking through a door with a short tap no longer sends you
        straight back to the room you came from.  The program counted two
        boxes that only touch at an edge as touching; the original game
        does not, and where you arrive in a room you stand right against
        the door back, so arriving without holding the key set it off.
        The same rule now holds for the game's other point, rectangle and
        line tests, which also brings a few rare moments back to the
        original game: a bullet that only touches the heart's edge (seen
        in five of the tested battles, one frame later) and Waterfall's
        bridge puzzle, which now finds the blocks next to each other as
        the original does.  (The regular build still has the old rule.)
      - Snow puzzle, a third level for slow PCs: "Plain" draws the snow as
        a plain white cover, with holes where you push it away and loose
        snow as small blocks (no dots at all).  Simple and Plain are also
        faster now.  While you push the snow on 386DX-40 timing (ms a
        frame, with a 387 / without one): Exact 232 / 440 (as in 6.13),
        Simple 63 / 70 (was 68 / 96), Plain 60 / 68.  snow=plain,
        -snowplain.
      - Flowey fight, a third level "Lite" (F1 -> Slow PC options, or
        floweyfast=lite, -liteflowey): the simpler picture cut further -
        the background behind Flowey (pipes, arms, vines, body, face) is
        drawn on every 8th picture and kept in between (Fast: every 3rd),
        the body's breathing and the TV hold one size, rotations move in
        steps four times coarser and the side stalks show every 16th
        frame.  What you dodge is still drawn every frame at its true
        place, and the fight itself is the same.  386DX-40 (ms a frame,
        with a 387 / without one): Fast 164 / 175, Lite 141 / 152.
      - The "486 full" quality (rooms 320x240 doubled, battles 640x480) now
        uses Fast or Lite for the Flowey fight too: the fight is drawn at
        320x240 and doubled like the rooms.  On a Pentium 100 that is 76 ms
        a frame instead of 218 (exact at 640x480).  Exact (floweyfast=off)
        and the "Pentium (all 640x480)" quality keep the exact fight.
      - Shaky text now also stills the monsters' speech bubbles in
        battles, whose letters wobble a little every frame (the game's own
        effect): with "Still in battles" or "Still" a bubble no longer has
        to be redrawn every frame once its text is typed.  Conversations
        keep their shaking unless you choose "Still".  The game itself is
        the same (checked in every room and battle).
      - SETUP has "Use the settings recommended for this PC": from the
        CPU it finds, on a 386 or a 486 below 50 MHz the 386 quality, Simple
        snow, still battle text, Fast typing and the Lite Flowey fight; on a
        faster 486 the 386 quality and Simple snow; on a Pentium the exact
        game.  Nothing is chosen unless you pick it (and Save).
      - The video modes in F1 and SETUP are listed from EGA through VGA to
        SVGA.

  * Version 6.15 (2026-11-28):
      - Two more sound rates: 8000 Hz (the least work for the processor)
        and 16000 Hz (between 11025 and 22050), besides 11025 and 22050.
        F1 -> Sample rate goes through all four; SETUP and UNDERTAL.CFG
        (rate=8000|11025|16000|22050|auto) too.  Each rate has its own
        copy of the music (MUSIC8.DAT, MUSIC11.DAT, MUSIC16.DAT next to
        MUSIC.DAT), so the music is never decoded at a higher rate than
        it is played.  The gain is small: in a battle on 386DX-40 timing,
        8000 Hz saves under 1 ms a frame against 11025 Hz.
      - The sound effects at 8000, 11025 and 16000 Hz come from their own
        filtered copies (SFX8.DAT, SFX11.DAT, SFX16.DAT), made from the
        game's original sounds: the effects at 11025 Hz no longer sound
        scratchy.  Every effect still starts, loops and ends exactly when
        it did; only what you hear changed.
      - Without these files the program plays as before (the music then
        comes from MUSIC.DAT or MUSIC11.DAT, the effects from SFX.DAT).
        Together they take about 110 MB.
      - A correction to 6.14's door fix: one of its quick tests could
        miss a collision whose edge lay between two whole pixels.  No
        tested room or battle had one; found by Gemini 4 Neon.

  * Version 6.16 (2026-11-28):
      - Long sessions on an 8 MB PC: after 15-20 minutes of play, room
        changes got slower and slower, and the game could freeze.  The
        program's big blocks of memory (a room's tiles and tile pictures,
        large images) were given back and asked for again at other sizes
        at every room change; the holes they left filled with small
        things, the next big block no longer fitted anywhere, and the
        program kept taking more memory until the DOS extender (CWSDPMI)
        had to swap to disk - slower with every room, and a freeze once
        the disk was too full for its swap file.  Big blocks now take
        whole pages of memory, which go back to CWSDPMI when they are no
        longer needed, whatever size comes next.  In a test of 240 room
        changes in Snowdin on an 8 MB 386DX-40 without a 387, the free
        memory never went below 256 KB and nothing was swapped (6.15 had
        none left after 120 changes).  Room changes take as long as
        before, and the pictures and the game are the same.
      - Faster battles: mirrored sprites are drawn a run of pixels at a
        time instead of pixel by pixel, and an 8 MB PC now also keeps
        half-size copies of the battle sprites (before, only PCs with more
        memory did).  386DX-40 with a 387, ms a frame, 6.15 -> 6.16:
        Papyrus 24.9 -> 22.0, Snowdrake 45.8 -> 42.3, Undyne 57.7 -> 51.3,
        Mettaton EX 89.9 -> 75.6, the Lost Souls 89.0 -> 84.1; without a
        387, Undyne 67.3 -> 61.4 and Mettaton EX 125.9 -> 113.3.  Simple
        and Plain snow in the snow puzzle are about 1 ms faster.
      - 6.15's extra sound files (MUSIC8.DAT, MUSIC16.DAT, SFX8.DAT,
        SFX11.DAT, SFX16.DAT) are no longer in this folder, so the sound is
        as in 6.14 again.  The program still uses them if they are put back.

  * Version 6.17 (2026-11-28):
      - Scenery effects: Reduced, an option for slow 386s and 486s (off
        unless you choose it: F1 -> Slow PC options -> Scenery effects,
        SETUP, effects=full|reduced in UNDERTAL.CFG, -lite / -nolite).
        Purely decorative motion - lava, waterfalls, glows, cogs, conveyor
        stripes, skies, steam, rain, talking portraits - is updated less
        often or drawn simpler, screen fades change the VGA palette instead
        of redrawing the whole screen, and shaking text is drawn still.
        Every event and random draw runs as before, so the game itself is
        the same (checked in every room and battle).  On a 386DX-40
        without a 387 the drawing work falls by about half in Hotland, by
        15% in Waterfall and by 7% in Snowdin town; battles hardly change.
        SETUP's recommended settings choose it on a 386 or a 486 below
        50 MHz.  Ported from the 286 build's 286 mode by Gemini 4 Neon.
      - The nine Japanese fonts are read from the disk only when the game
        is played in Japanese: 165 KB more free memory for everything else.
      - SETUP's Quality line no longer names a sound rate or a resolution
        that it does not decide.  The sample rate is its own setting (only
        Automatic follows the quality: 11025 Hz with 386 quality, else
        22050 Hz), and a 320-wide video mode draws everything at 320 whatever
        the quality, so there the quality changes the transparency only;
        the resolutions are named for the 640x480 modes.

  * Version 6.18 (2026-11-29):
      - Scenery effects: Reduced now also simplifies the fog before the
        Papyrus fight: it grows and fades in eight steps as you walk, its
        texture stands still between them, and it is drawn see-through for
        real (as the game makes it) instead of dotted, so that a scrolling
        screen is no longer drawn again whole.  With Reduced, Waterfall's
        river ripples also keep their held pictures while the screen
        scrolls.  On a 386DX-40 without a 387, as played (sound on): the
        walk through the fog takes 36 s instead of 86 s; while the fog
        grows the game runs at 17 steps a second instead of 3 and shows 5
        pictures a second instead of 3, after that 29 steps instead of 15
        and 7 pictures instead of 5.
      - Motion, a new slow-PC option (F1 -> Slow PC options -> Motion,
        SETUP, motion=classic|even in UNDERTAL.CFG, -motion classic|even).
        Even steps shows every Nth frame, the same N for as long as the PC
        keeps up with it, so every picture moves the scene by the same step
        - but fewer pictures than As before, which shows a frame whenever
        the PC is in time (Snowdin town on a 386DX-40 without a 387: 7 a
        second instead of 15).  The game is the same either way.
      - The settings changed in the game (F1, and vsync with F11) are kept
        for the next start, in LAST.CFG beside UNDERTAL.CFG.  UNDERTAL.CFG
        stays the defaults: F1's Defaults line saves the settings as the
        defaults (Save these) or goes back to them at once (Go back to
        them), and saving in SETUP makes its settings the ones used; each
        deletes LAST.CFG.  Settings given on the command line still win.
      - The summary shown when the game ends says "changes only" for the
        screen update that sends only what changed (it said "ISA", also on
        a PCI card).

  * Version 6.19 (2026-11-29):
      - The last Flowey fight, Fast and Lite: the vine attack no longer
        makes the game draw all of Flowey on every picture (the vines lay
        between his layers and stopped the reuse of his body).  The vines
        are now drawn as flat bands of their colour, at full length from
        the start, and their warning lines after his body; his face is put
        back over both, so they still come out from behind him.  The
        flamethrowers' flames turn in 4-degree steps (Lite: not at all).
        What these attacks leave in memory is given back right after, so
        an 8 MB PC has to read fewer images again.  The hit boxes, and the
        whole game, are the same as before; Exact is unchanged.  On a
        486DX2-66 with 8 MB, as played: the vine attack shows 15 pictures
        a second instead of 13 with Fast and 18 instead of 13 with Lite,
        the bombs 23 instead of 20 with Lite (the game at full speed in
        all of them).
      - When memory is short, images are dropped faster: the game looks
        only at the images it holds instead of all 12000 (it drops the
        same one as before).
  * Version 6.20 (2026-11-29):
      - Hit tests against a turned or scaled shape (the last Flowey fight's
        vines, many bullets) are much cheaper: only the pixels of the
        heart's box that can lie on the shape are tested, and a box that
        lies wholly beside it costs a few sums.  The hits are exactly the
        same as before (checked against 6.19 in every battle and room).
        The vine attack on a 386DX-40 (Lite): the game runs 17 steps a
        second instead of 13 with a 387 and 12 instead of 9.5 without
        one, 1.7 pictures a second instead of 1.3; on a 486DX2-66 it shows
        20 pictures a second instead of 18 with Lite, 18.5 instead of 15
        with Fast.
  * Version 6.21 (2026-11-29):
      - Lite (floweyfast=lite) in the last Flowey fight, much faster on a
        386: Flowey's body stays a still picture during attacks (redrawn
        between them), small screen shakes are not shown, turned bullets
        use coarser steps, the vines are flat bands, and hits on the heart
        use a cheaper test.  The fight's logic,
        attacks and random numbers are the game's (checked against the
        exact picture mode frame by frame).
      - Lite's pacing there: when a PC cannot show 12 pictures a second
        (10 without a 387), the fight runs a little slower, down to 27
        game steps a second (22 without a 387), and back to full speed
        when it can.
      - 386DX-40 with a 387, Lite, pictures a second (6.20 -> 6.21):
        vines 1.5 -> 9.8, flames 2.6 -> 12.5, bombs 2.1 -> 5.6, eye shots
        1.8 -> 6.5, gloves 1.5 -> 2.8; without a 387: vines 1.2 -> 9.6.
        Exact and Fast are the same as in 6.20 (checked in every battle
        and room).
  * Version 6.22 (2026-11-29):
      - A new choice for the last Flowey fight: floweyfast=low (F1 -> Slow
        PC options -> Flowey fight -> Low; or -lowflowey).  It is Lite with
        half the rows: the fight is drawn and sent to the card at 100 lines,
        each shown twice as tall (VGA mode Y), so it looks chunkier but
        draws and sends about half as much.  The game is the same as Lite.
        386DX-40 with a 387, pictures a second, Lite -> Low: vines 9.8 ->
        12.8, flames 12.5 -> 14.5, bombs 5.6 -> 8.0, eye shots 6.5 -> 8.5,
        gloves 2.8 -> 4.0; without a 387: vines 9.6 -> 12.1.  Lite stays
        the default.
      - Lite: the glove soul's button, the eye shots kept far off and the
        explosions cost less (explosions show fewer of their frames).
  * Version 6.23 (2026-12-03):
      - The soul looks like a heart again at 320x240 and 320x200.  Battles
        are 640x480 screens; drawn at 320x240 the 16x16 heart was sampled
        every second pixel, so it came out lopsided - a notch off the
        middle, a flat bump - and changed shape as it moved.  The hearts
        (red, blue and its turned forms, green, yellow, purple, orange, the
        broken heart, Toriel's, Mettaton's) are now made from 2x2 blocks of
        the original: the same even 8x8 heart wherever it stands.  In the
        320x200 modes a battle's picture is squeezed (about one row in seven
        is left out), which cut a row or two off the heart - often its bumps
        or its tip; its rows now go onto rows the screen shows, a 7 or 6 row
        heart with all its parts.  Only the picture changes (the hits are
        the game's).
      - Low (6.22) is gone.  Its place in F1 -> Slow PC options -> Flowey
        fight is taken by Plain (floweyfast=plain, -plainflowey; an old
        floweyfast=low is read as Plain): Lite with simpler attacks, for
        386s.  The big animations show fewer of their pictures (the finger
        guns and the bombs' blast every 16th, the flames and the mouth balls
        every 8th, the others every 4th; the flytrap every 2nd, its flies'
        wings still), turned sprites turn in 22.5-degree steps (the knives,
        the gloves; the mouths stand upright), sizes change in steps of a
        16th (the mouth balls' pulse, the flies shrinking), and the flytrap
        and the bombs' blasts are drawn over Flowey's body instead of between
        its layers, so that his body is kept through those attacks instead
        of being drawn again for every picture.  On an 8 MB PC these attacks
        no longer read the same pictures from the disk again and again.
        What you dodge is where it is (to a pixel or two), and the fight
        itself - attacks, timing, HP, random numbers - is the same (checked
        against the exact fight frame by frame, phases 1-7).
      - The knife soul's 42 knives and the 30 balls trailing the mouth balls
        are moved by the program itself instead of the game's script (the
        same positions, checked frame by frame).  SETUP's recommended
        settings now choose Plain on a 386 (Lite on a 486 below 50 MHz).
      - Every NPC, sign and box in the rooms (a dozen in Snowdin's town) and
        the game's clock no longer run a script every step that does nothing
        until you talk to them.  The same game (checked: every room and
        every battle, 633513 pictures and game states identical to 6.22).
      - Scenery effects: Reduced: Snowdin's drifting snow takes its sway
        from a table instead of a sine function (~4% of a 386's time there
        without a 387).  The snow drifts a little differently; nothing in
        the game depends on it.
      - 386DX-40 (PCem rig: ET4000 on 16-bit ISA, 8 MB, MS-DOS 6.00, mode Y),
        pictures a second, 6.22 Lite -> 6.23 Plain; with a 387: the flytrap
        with the mouth balls 1.1 -> 3.0 (and the fight itself at 26 game
        steps a second instead of 11), the mouth balls 2.0 -> 3.0, the bombs
        3.2 -> 4.8, the knife soul 2.6 -> 4.1 (6.23 Lite 3.5); without a
        387 (UTNOFPU.EXE): the flytrap with the mouth balls 1.0 -> 3.1 (22
        steps a second instead of 10), the knife soul 2.9 -> 4.2.  Lite
        itself looks and runs as in 6.22 (the knife soul a little faster).
        Snowdin's town without a 387 and Scenery effects Reduced: 14.1 ->
        17.3 pictures a second; with a 387 (Full) 18.9 -> 19.3.  Battles are
        unchanged this time.
  * Version 6.24 (2026-12-03):
      - Speech bubbles have new letters.  In battles the game's 640x480
        screens are drawn at 320x240, and the bubbles' text (Flowey, Toriel,
        Undyne, Alphys, the monsters) came out in a font 3 pixels wide so
        that the letters fit the game's spacing - m, w, M, N and W were hard
        to read.  The new letters are 1 to 5 pixels wide (most 4; m, w, M,
        T, V, W, X, Y 5; i, l, j and punctuation 1-2), a pixel apart, with
        words 4 pixels (or 3) apart.  Each line is laid out once from the
        whole text, so it does not move while it is typed; it starts where
        the game starts it and ends no further than the game's own line
        (the bubbles are made for that).  A line that would not fit takes
        the old narrow letters for a few kinds of letter, or closer words; a
        text where even that is not enough (Mettaton's closely spaced
        capitals) is drawn as before.  The letters keep the bubbles' wave up
        and down, not the one sideways (letters a pixel apart would touch).
        Only the picture changes (checked: every battle and room, the game
        the same as 6.23's; Papyrus's and sans's fonts are as they were).
      - The soul segments of the last Flowey fight on a 386 (Plain): the
        black behind them is drawn by the program itself (it was the game's
        script there, about a millisecond of every frame of a 386); the
        shoes' music notes take their sine and cosine from one calculation
        instead of two; the book's flying words and its scrolling pages run
        in built-in code, and in Plain each word is drawn once and its
        pixels kept (a word moves in whole pixels: up to half a pixel off);
        the knives' tests are cheaper.  386DX-40 (PCem rig: ET4000 on 16-bit
        ISA, 8 MB, MS-DOS 6.00, mode Y) with a 387, Plain, pictures a
        second, 6.23 -> 6.24: the knives 4.1 -> 4.8, the shoes 6.2 -> 7.6,
        the book 5.9 -> 7.6, the pan 6.4 -> 6.6, the gun 16.9 -> 17.3; the
        gloves stay at 2.7 (sixty-odd turning gloves: the game falls behind
        and shows every tenth frame, the most it may leave out).  The fight
        itself is the same (checked against the exact fight frame by frame,
        phases 1-7, and the DOS program against 6.23's, phases 1-4).
      - Battles: most bullets clip themselves to the battle box with a
        script every frame (draw_self_border: ten numbers worked out and
        kept) - now done by the program itself; things that change their
        direction or speed (bullets that turn every step) and turned
        bullets' boxes take sine and cosine from one calculation instead of
        two.  The same numbers and pictures (checked in all 255 battles,
        and the DOS program against 6.23's in nine of them).  386DX-40 with
        a 387, Snowdin's battles, pictures a second, 6.23 -> 6.24:
        Snowdrake and Jerry's bullets 6.6 -> 8.0, Snowdrake's claws 7.0 ->
        7.6, Chilldrake's 7.6 -> 8.1; the menus about the same (10.8 ->
        10.7).  (One run each; a run of the same build can differ by a few
        tenths.)
        The rest of a battle's time on a 386 is mostly each bullet's and
        monster's own script - many different ones, left for later.
      - F1: Battle text went on from Reduced to a fourth setting that does
        not exist and could crash the game; Snow, Still text and Typing had
        the same slip (their fourth step acted as another setting while it
        showed the first one).  Fixed.
      - 8 MB PCs: the new parts of the program, and a few tables of the
        last Flowey fight, take their memory only when they are first used:
        the program leaves about 30 KB more free memory than 6.23's did (for
        the game's caches of pictures, sounds and code).
  * Version 6.25 (2026-12-05):
      - The program's built-in versions of the game's busiest scripts
        (the speed-ups of 6.13 to 6.24: the snow puzzle, the fog, the lava,
        the waterfalls, the dialogue boxes, the battles' bullets, the last
        Flowey fight and others) were written again from scratch, from
        written descriptions of what each one must do, by a writer who
        never saw the old code.  The game is the same: checked against 6.24
        frame by frame in every battle and every room (pictures and the
        game's state, also with the 386 settings) and in the last Flowey
        fight in every picture mode.  One small difference you can see:
        the letters of the battle screen's bottom line (name, LV, HP) at
        320x240 were drawn anew and look slightly different.
      - Faster than 6.24 in every test window (instruction counts on a PC,
        57 windows; not yet timed on a 386): battles 2-7 %, rooms up to a
        third (the snow puzzle 19 %, pushing the snow 7-30 %, the fog with
        the 386 settings 15 %), the last Flowey fight 22-41 % (Fast),
        19-74 % (Plain) and 28-75 % (Lite; it draws exactly what it did).
      - A new level for the last Flowey fight, between Lite and Plain:
        "386" (F1 -> Slow PC options -> Flowey fight, floweyfast=386, or
        -386flowey).  It is Lite with three more cuts: the book soul's
        flying words are drawn from kept pictures at whole pixels, big
        turned pictures (the gun) turn in steps four times coarser, and the
        gloves turn with cheaper numbers (at most a 32768th of a pixel
        off).  What you dodge is still drawn every frame at its true place
        (the gun's place and hits are exact; only its drawn angle is
        coarser), and the fight itself is the same.  Against Lite, on a
        PC: the book soul 13 % faster, the gun soul 17-20 %.
  * Version 6.26 (2026-12-06):
      - Checking the game files.  SETUP has "Check the game files": it
        reads the five data files and compares them with the ones the
        installer made (size and CRC-32), and says for each one OK,
        DAMAGED, MISSING or WRONG SIZE - for a copy that went wrong on its
        way to the DOS PC (a bad floppy, CF card or cable).  About 160 MB
        to read: a few minutes on a 386; Esc stops it.  UNDERTAL -checkdata
        does the same from the DOS prompt and ends with an error level of 1
        if a file is not as installed.  The installers have "Check a DOS
        folder..." (or --check FOLDER): the same check by SHA-256 in
        seconds on the modern PC, for example on the CF card before it
        goes into the DOS PC, and it also tells whether the DOS programs
        are the installer's.  The game itself is unchanged.
  * Version 6.27 (2026-12-06):
      - The last Flowey fight on a 386: the heavy attacks no longer drop
        to a picture or two a second while the light rounds run smoothly.
        The fight's levels are now in order, each one simplifying more
        than the one before: Exact, Fast, Lite, Plain, 386 (F1 -> Slow
        PC options -> Flowey fight).  The 386 level now has everything
        Plain has, 6.25's own cuts, and three new ones for the heavy
        attacks:
          - what can hurt you in the flytrap, flamethrower, bomb and
            mouth-beam attacks is drawn on top of Flowey's kept body, so
            his body is no longer drawn anew in every picture of those
            attacks;
          - the flames and the eye shots are drawn from unturned copies
            (as Lite draws them);
          - a fading blast is drawn solid until it has mostly faded, then
            dithered as before.
        What you dodge is still drawn in every picture at its true place
        and size, and the fight itself (hits, timing, HP, random numbers)
        is the same as the exact fight's.  Work per window against 6.26's
        386 level (instruction counts on a PC; not yet timed on a 386):
        the flytrap attack 61 % less, the flames 58-64 %, the mouth beam
        66 %, the bombs 50 %, the vine mouths 33 %; the knife round about
        the same.  SETUP's settings for a 386 now choose the 386 level
        (they chose Plain).
      - Lite and Plain draw the same pictures as in 6.26, 1-5 % faster.
        Plain is still slower than Lite in the flame and eye attacks;
        that is next.
      - F1 menu: the Flowey fight's help lines say what each level adds
        and no longer name 320x240 on a 320x200 screen; the Battle text
        line likewise.
      - floweyfast= in UNDERTAL.CFG keeps its words (on, lite, plain, 386,
        off): nothing to change in an existing file.
  * Version 6.28 (2026-12-06):
      - The last Flowey fight, Plain: it now has the heavy attacks' cuts
        that 6.27 gave the 386 level (the flytrap, flamethrowers, bombs and
        mouth beam over the kept body, unturned flames and eye shots,
        simpler fading blasts), so it is faster than Lite everywhere: about
        a third to two thirds of Lite's work in the heavy attacks, up to 17 %
        less in the soul segments.  What you dodge is still drawn at its
        true place, and the fight is the same as the exact one.  The 386
        level is Plain with the gloves' cheaper turning on top.
      - Battles with many bullets (Toriel's fire): the program stops
        keeping its list of what changed on the screen when most of the
        picture changes anyway, and draws directly: about 9 % less work in
        Toriel's heaviest attack.  The same pictures and the same game.
      - Lite draws the same pictures as before.
  * Version 6.29 (2026-12-07):
      - VGA 320x200 paged (mode Y) without vsync: no more vertical
        stripes, 4 pixels apart, over things that move (the user, PCem
        with an ET4000).  The program wrote the whole picture's first
        plane, then the second, the third and the fourth, while the card
        was showing that page: for a moment moving things had some of
        their four pixel columns new and some old.  It now writes a band
        of 8 rows at a time with all four planes, so at most a few rows
        tear for a moment, as in mode 13h.  The same picture once
        written, at the same speed.  (-noringband gives the old order.)
      - What paged mode gains: without vsync it moves the picture with the
        card's start address when a room scrolls, so it sends far fewer
        bytes there than mode 13h; in battles and the last Flowey fight,
        where the picture stands still, it sends about as much as 13h.
        With vsync it gives a tear-free picture.
  * Version 6.30 (2026-12-08):
      - Busy battles on a 386 (timed with the DOS programs at about a
        386DX-40's speed, with / without a 387, step + draw a frame):
          Asgore's fire (hundreds of flames)   349 -> 160 ms / 560 -> 363 ms
          Napstablook's speech bubbles           35 ->  24 ms /  52 ->  38 ms
          Toriel's fire                           36 ->  34 ms /  62 ->  60 ms
        Translucent sprites no longer build colour tables the 386
        quality never uses; turned sprites (Asgore's spear) are drawn
        faster; the waving letters of the monsters' speech bubbles and
        the busiest bullets of Toriel, Napstablook and Asgore now run as
        built-in code instead of the game's scripts; the first frame of
        a battle is about a quarter of a second shorter.  The game and
        its pictures are exactly the same (checked against 6.29 in every
        battle and room, frame by frame).  The monster dust and
        Napstablook's tears are next.
      - Fewer pauses from the disk (an early IDE disk without a disk
        cache, as on a 386):
          - Saving rewrites FILE0, FILE9 and UNDERTALE.INI in place
            instead of creating them anew, so DOS no longer frees and
            allocates their clusters at every save: fewer FAT and
            directory writes, each a move of the disk's head.  The files
            are the same.
          - The files in the save folder are read once and kept: the
            title screen read UNDERTALE.INI once for every setting it
            shows (64 times), and every save read it again.
          - Music is read in 16 KB pieces (about 3 seconds of it at
            11 kHz) instead of 8 KB: half as many of the small pauses a
            read can make.  The music is the same.
  * Version 6.31 (2026-12-08):
      - Busy battles on a 386 without a math co-processor (UTNOFPU.EXE),
        and with a slow one: a sprite at a position between pixels (a
        moving bullet nearly always is) has its drawing set up in whole
        numbers, falling back to the exact floating-point sums only
        where the result could round the other way.  Without a 387, at
        about a 386DX-40's speed, step + draw a frame:
          Toriel's fire     62 -> 48 ms  (6.29: 62, 6.30: 60)
          Asgore's fire    560 -> 304 ms (6.29: 560, 6.30: 363)
        UNDERTAL.EXE takes the same path where it finds the 387 slower
        than whole-number sums, as on a 386.  The game and its pictures
        are the same (checked against 6.29 in every battle and room).

  * Version 6.32 (2026-12-08):
      - Scenery effects: Reduced draws a monster's dust thinner: one
        particle in four.  The particles still exist and move as before,
        so the game is the same; only fewer of them are drawn.  With
        Reduced and the other 386 options, at about a 386DX-40's speed,
        step + draw a frame while a monster turns to dust:
          with a 387       72 -> 59 ms
          without a 387    97 -> 84 ms
        Command line: -litedust N draws one particle in 2^N (0: all).
        Without Reduced nothing changes (checked against 6.31 in every
        battle and room, frame by frame).

  * Version 6.33 (2026-12-08):
      - Busy battles faster on a 386.  At about a 386DX-40's speed, a
        frame (step, draw and show) with the 386 options:
                                       with a 387     without a 387
          Asgore's fire                157 -> 127 ms  304 -> 204 ms
          a monster turning to dust     59 ->  38 ms   84 ->  50 ms
          Toriel's fire                 34 ->  32 ms   48 ->  41 ms
        and in the default game (no Slow PC options):
          Asgore's fire                 97 ->  81 ms  208 -> 161 ms
          a monster turning to dust     71 ->  59 ms   98 ->  83 ms
        A monster turning to dust now runs as part of the program
        instead of the game's own interpreted code; moving sprites at
        full size in a battle (the dust, Asgore's fireballs) are drawn
        with whole numbers; the sines of Asgore's fire are worked out
        once for all the fireballs that share them; turned sprites far
        off the screen (Asgore's broken MERCY button) are skipped; and
        a turned sprite's pixels (Asgore's spear) take fewer steps.
        The game and its pictures are the same (checked against 6.32 in
        every battle and room, frame by frame).
      - Scenery effects: Reduced: the dust particles that 6.32 did not
        draw are not made at all (the picture is 6.32's), and Asgore's
        orange embers are drawn one in two.  The game is the same.

  * Version 6.34 (2026-12-08):
      - Busy battles faster on a 386.  At about a 386DX-40's speed, a
        frame (step, draw and show) with the 386 options:
                                       with a 387     without a 387
          Asgore's fire                127 ->  98 ms  204 -> 144 ms
          a monster turning to dust     38 ->  34 ms   50 ->  44 ms
          Toriel's fire                 32 ->  30 ms   41 ->  36 ms
          Napstablook's tears           28 ->  24 ms   51 ->  41 ms
          Napstablook's speech bubbles  24 ->  24 ms   38 ->  32 ms
        and in the default game (no Slow PC options):
          Asgore's fire                 81 ->  69 ms  161 -> 146 ms
          a monster turning to dust     59 ->  57 ms   83 ->  74 ms
        Asgore's orange embers are made by the program itself instead of
        the game's own interpreted code.  Asgore's fire: the sines that
        its fireballs share are now really worked out once (6.33's store
        of them missed every time), the test whether a fireball is near
        your SOUL uses whole numbers, the turned spear's pixel walk
        jumps over the empty parts of the picture (about 5400 steps a
        frame instead of 12000), and the screen's fade is written four
        pixels at a time.  Falling dust and embers move without their
        two multiplications; the box of a turned sprite (Napstablook's
        tears) is found without sine and cosine; waving text (in
        Napstablook's speech bubbles) turns and places its letters with
        whole numbers; Toriel's flames keep their sines.  In busy
        battles a frame is drawn whole when comparing it with the last
        one would cost more than it saves.  The game and its pictures
        are the same (checked against 6.33 in every battle and room,
        frame by frame).
      - Scenery effects: Reduced: Asgore's embers are made and drawn one
        in four (6.33: drawn one in two).  Where a battle frame is drawn
        whole, a fade over the whole screen steps instead of fading
        smoothly (the end of Undyne's spears in Waterfall).  The game is
        the same.

  * Version 6.35 (2026-12-08):
      - Busy battles faster on a 386.  At about a 386DX-40's speed, a
        frame (step, draw and show) with the 386 options:
                                       with a 387     without a 387
          Asgore's fire                 98 ->  65 ms  144 ->  89 ms
          a monster turning to dust     34 ->  34 ms   44 ->  40 ms
          Toriel's fire                 30 ->  28 ms   36 ->  33 ms
          Napstablook's tears           24 ->  24 ms   41 ->  38 ms
          Napstablook's speech bubbles  24 ->  23 ms   32 ->  29 ms
        and in the default game (no Slow PC options):
          Asgore's fire                 69 ->  69 ms  146 -> 143 ms
          a monster turning to dust     57 ->  56 ms   74 ->  70 ms
        Asgore's fight: the 22 pieces of the broken MERCY button, which
        keep falling far below the screen for the rest of the fight,
        are turned by the program's own code instead of the game's
        interpreted code; the test whether a fireball is near your SOUL
        no longer works out each fireball's whole position; the
        fireballs' small copies are kept and drawn cheaper.  Without a
        387, a turned sprite (Napstablook's tears, Asgore's spear) is
        set up with whole numbers, and letters (waving, shaking, small)
        are placed with fewer floating-point steps.  The game and its
        pictures are the same (checked against 6.34 in every battle and
        room, frame by frame).
      - Scenery effects: Reduced: Asgore's embers are made and drawn one
        in eight (6.34: one in four); his held spear and hands are drawn
        from a kept picture, turned to the nearest quarter of a degree
        and placed on whole pixels (at most half a pixel off at their
        ends); the MERCY button's pieces are removed about two seconds
        after the button breaks, once they can never be seen again.
        The game is the same.

  * Version 6.36 (2026-12-08):
      - Asriel's two fights and Sans's Gaster Blasters much faster on a
        386.  At about a 386DX-40's speed, a frame (step, draw and show)
        with the 386 options:
                                        with a 387       without a 387
          Asriel's first fight        1052 -> 278 ms  1138 ->  336 ms
          Asriel's final form          286 -> 183 ms   540 ->  258 ms
          Sans's Gaster Blasters       178 ->  65 ms  1080 ->  105 ms
          Mettaton EX                   61 ->  62 ms   114 ->   92 ms
          Mettaton NEO                  85 ->  79 ms    92 ->   86 ms
          Muffet                        44 ->  44 ms    76 ->   59 ms
          Undyne the Undying            54 ->  54 ms    80 ->   68 ms
        and in the default game (no Slow PC options):
          Asriel's first fight        1041 -> 984 ms  1127 -> 1071 ms
          Asriel's final form          171 -> 171 ms   195 ->  187 ms
        Sans's Gaster Blasters, turned a quarter or half turn, are drawn
        by looking each pixel up in tables.  Without a 387, the edges of
        their beams, thin lines (Mettaton's ratings graph, Muffet's
        threads, the trails in Asriel's final form) and the corners of
        filled shapes are worked out with whole numbers wherever that
        gives the same pixels.  Tinted sprites keep more colour tables
        (64 instead of 16), and a stretched sprite's row that repeats the
        row above is copied.  The game and its pictures are the same
        (checked against 6.35 in every battle and room, frame by frame).
      - Scenery effects: Reduced: Asriel's rainbow tunnel walls (in both
        his fights) are drawn once a pixel and solid instead of in up to
        13 half-transparent layers, so they look brighter and plainer.
        On a 386, turn Scenery effects to Reduced for his fights: in the
        default game his first fight still takes about a second a frame.
        The game is the same.

  * Version 6.37 (2026-12-09):
      - Asriel's two fights faster on a 386 with Scenery effects:
        Reduced, and Glyde and Memoryhead without a 387.  At about a
        386DX-40's speed, a frame (step, draw and show) with the 386
        options:
                                        with a 387       without a 387
          Asriel's first fight         278 -> 184 ms   336 ->  232 ms
          Asriel's final form          183 -> 173 ms   258 ->  214 ms
          Glyde                        179 -> 179 ms   232 ->  218 ms
          Memoryhead                    34 ->  34 ms    95 ->   75 ms
        In the default game (no Slow PC options) his fights take as
        long as in 6.36 (his first fight about a second a frame): on a
        386, turn Scenery effects to Reduced for them.
      - Scenery effects: Reduced: Asriel's afterimages in his first
        fight are drawn only while they are still bright (at least a
        quarter opaque), and one in two of those; the star trails in
        his final form are drawn as lines between whole pixels, up to
        four pixels wide and still tapering.  His tunnel walls stay
        solid, as in 6.36: drawn like the original's half-transparent
        layers they cost about 100 ms more a frame.  The game is the
        same.
      - Without a 387, a sprite turned by a whole number of degrees
        (Glyde's shots) takes its sine and cosine from a table, and a
        part of a sprite whose height is not a whole number of pixels
        (Memoryhead's slices) is placed with whole numbers.  The game
        and its pictures are the same (checked against 6.36 in every
        battle and room, frame by frame).

  * Version 6.38 (2026-12-09):
      - Asriel's first fight about three times faster on a 386 in the
        default game, and his final form, Mettaton EX and NEO, Undyne
        the Undying and the Lost Souls faster.  At about a 386DX-40's
        speed, a frame (step, draw and show):
                                        with a 387       without a 387
          In the default game:
          Asriel's first fight        984 -> 345 ms  1064 ->  408 ms
          Asriel's final form         171 ->  96 ms   187 ->  107 ms
          With the 386 options:
          Asriel's first fight        184 -> 145 ms   232 ->  203 ms
          Asriel's final form         173 -> 125 ms   214 ->  165 ms
          Mettaton EX                  62 ->  51 ms    92 ->   81 ms
          Mettaton NEO                 79 ->  46 ms    86 ->   53 ms
          Undyne the Undying           54 ->  46 ms    68 ->   60 ms
          Lost Souls Toriel, Asgore    59 ->  51 ms    93 ->   82 ms
          Muffet                       44 ->  42 ms    59 ->   57 ms
      - In the default game the game and its pictures are the same as
        6.37's: where transparency is dithered (on a 386), Asriel's
        tunnel walls are put together once a pixel from the topmost
        of their up to 13 half-transparent layers, which gives the
        same picture; the ring of fire of the Lost Souls and of
        Asgore, the bodies of Muffet and Undyne the Undying and
        Mettaton EX's ratings run as native code; colour tables are
        made only for the colours a picture uses (Asriel's stars);
        dithered and turned translucent sprites skip the pixels they
        leave alone.
      - Scenery effects: Reduced: Asriel's tunnel walls a step coarser
        (each even row of their picture also on the row below); the
        half-dark shading during the attacks of Mettaton (box form and
        EX), Undyne, Undyne the Undying and the Lost Souls Undyne and
        Alphys drawn in every other row instead of a checkerboard,
        except over the HP line and the buttons, which stay as legible
        as before; Mettaton NEO's wings drawn unturned; Undyne the
        Undying's turned body parts from kept pictures.  The game is
        the same.

  * Version 6.39 (2026-12-09):
      - With Scenery effects: Reduced, Asriel's first fight takes
        about 30% less time a frame on a 386, and his final form and
        Mettaton EX are faster.  At about a 386DX-40's speed, a frame
        (step, draw and show):
                                        with a 387       without a 387
          With the 386 options:
          Asriel's first fight        145 -> 102 ms   203 ->  147 ms
          Asriel's final form         125 -> 111 ms   165 ->  152 ms
          Mettaton EX                  51 ->  49 ms    81 ->   79 ms
          In the default game:
          Asriel's final form          96 ->  93 ms   107 ->  105 ms
      - In the default game the game and its pictures are the same as
        6.38's.  Mettaton EX's body runs as native code and his
        ratings keep their text from frame to frame; Asriel's star
        trails are drawn without a test at each pixel.  64 KB more
        memory is free on an 8 MB PC: tables are made when they are
        first needed.
      - Scenery effects: Reduced: Asriel's tunnel walls are redrawn
        every other frame in both his fights (the frame between shows
        the walls of the frame before), and his afterimages are two
        frames apart instead of one.  The game is the same.

  * Version 6.40 (2026-12-09):
      - Mettaton's quiz, Pyrope and the Royal Guards faster on a 386,
        and Asriel's fights again.  At about a 386DX-40's speed, a
        frame (step, draw and show):
                                        with a 387       without a 387
          With the 386 options:
          Mettaton's quiz              43 ->  27 ms    55 ->   38 ms
          Pyrope (two)                 41 ->  27 ms    50 ->   35 ms
          Royal Guards 01 and 02       37 ->  32 ms    46 ->   39 ms
          Royal Guards 03 and 04       37 ->  31 ms    47 ->   39 ms
          Asriel's first fight        102 ->  73 ms   147 ->   93 ms
          Asriel's final form         111 ->  97 ms   152 ->  130 ms
          In the default game:
          Asriel's first fight        345 -> 324 ms   408 ->  362 ms
          Asriel's final form          93 ->  91 ms   105 ->  102 ms
      - In the default game the game and its pictures are the same as
        6.39's: Asriel's walls, stars, trails, afterimages and final
        form, his check text (the infinity sign) and the bodies of
        the Royal Guards, Mettaton's box form and Pyrope run as
        native code.  The new code takes 64 KB, so an 8 MB PC has as
        much free memory as with 6.38.
      - Scenery effects: Reduced: in those three bodies a part turned
        by 5 degrees or less is drawn upright (Mettaton's box no
        longer rocks, the guards' fists and Pyrope's heads no longer
        tilt) and the guards' legs and shoes no longer breathe;
        Asriel's check text is drawn still, as other text is with
        Shaky text: still.  The game is the same.

  * Version 6.41 (2026-12-09):
      - The Royal Guards, Vulkin and Tsunderplane, Mettaton's quiz,
        Pyrope and Asgore faster on a 386.  At about a 386DX-40's
        speed, a frame (step, draw and show):
                                        with a 387       without a 387
          With the 386 options:
          Royal Guards 01 and 02       32 ->  25 ms    39 ->   32 ms
          Royal Guards 03 and 04       31 ->  25 ms    39 ->   32 ms
          Vulkin and Tsunderplane      38 ->  31 ms    49 ->   41 ms
          Mettaton's quiz              27 ->  24 ms    38 ->   30 ms
          Pyrope (two)                 27 ->  24 ms    35 ->   30 ms
          Asgore                       65 ->  63 ms    89 ->   86 ms
          In the default game:
          Asgore                       69 ->  67 ms   144 ->  142 ms
      - In the default game the game and its pictures are the same as
        6.40's: Vulkin's clouds and body, Tsunderplane's body,
        Asgore's body, the purple glow of his fight and the quiz's
        answers run as native code.  The new code takes 64 KB: on an
        8 MB PC 1868 KB are free when the game starts (as in 6.36),
        and the battles run as fast as with 16 MB.
      - Scenery effects: Reduced: Vulkin's smoke puffs no longer spin
        and his face no longer stretches; the purple glow at the
        bottom of Asgore's fight has five steps instead of ten; the
        guards' falchions and Pyrope's feet turn in whole-degree
        steps; with Shaky text: still the quiz's answers no longer
        jitter.  The game is the same.

  * Version 6.42 (2026-12-09):
      - The Lost Souls' ring of fire, Sans's Gaster Blasters and
        Undyne the Undying faster on a 386.  At about a 386DX-40's
        speed, a frame (step, draw and show):
                                        with a 387       without a 387
          With the 386 options:
          Lost Souls Toriel, Asgore    50 ->  36 ms    82 ->   64 ms
          Sans's Gaster Blasters       66 ->  62 ms   106 ->  101 ms
          Undyne the Undying           46 ->  45 ms    59 ->   58 ms
          In the default game:
          Lost Souls Toriel, Asgore    49 ->  33 ms    80 ->   60 ms
      - In the default game the game and its pictures are the same as
        6.41's.  Sans's Gaster Blasters, Mettaton NEO's body and the
        shading of Mettaton's attacks run as native code.  In a
        battle where drawing only the changed parts of the screen
        costs more than drawing all of it (the Lost Souls' ~120 fire
        bullets), the whole screen is drawn.  On an 8 MB PC 1932 KB
        are free when the game starts (6.41: 1868): the tables for
        see-through drawing are made when they are first needed.
      - Scenery effects: Reduced: screens drawn whole have the Reduced
        look, so it now shows on more frames of these battles: the
        guards' falchions and Pyrope's feet turn in whole-degree
        steps, the see-through shading of Mettaton EX's and Undyne
        the Undying's bodies is drawn in rows, and the pattern in
        the wings of Asriel's final form is solid.  The game is the
        same.

  * Version 6.43 (2026-12-09):
      - Sans's Gaster Blasters faster on a 386, and Memoryhead,
        Undyne the Undying and Mettaton EX faster without a 387.
        At about a 386DX-40's speed, a frame (step, draw and show):
                                        with a 387       without a 387
          With the 386 options:
          Sans's Gaster Blasters       62 ->  57 ms   101 ->   88 ms
          Memoryhead                   35 ->  35 ms    76 ->   69 ms
          Undyne the Undying           45 ->  44 ms    58 ->   55 ms
          Mettaton EX                  49 ->  49 ms    78 ->   76 ms
          In the default game:
          Sans's Gaster Blasters       33 ->  33 ms    43 ->   42 ms
      - The game and its pictures are the same as 6.42's, with or
        without the 386 options.  A turned picture drawn again with
        the same numbers, or moved by whole pixels, is drawn from the
        pixels it drew before, which helps Sans's Gaster Blasters
        most, and Memoryhead's rows are worked out in whole numbers
        where that gives the same values.  An 8 MB PC has as much
        memory free as with 6.42 (1932 KB at the start of the game).

  * Version 6.44 (2026-12-09):
      - Glyde's fight faster on a 386, and Asriel's final form,
        Mettaton EX and Asgore a little faster.  At about a
        386DX-40's speed, a frame (step, draw and show):
                                        with a 387       without a 387
          With the 386 options:
          Glyde                       181 -> 158 ms   220 ->  189 ms
          Asriel's final form          97 ->  95 ms   130 ->  128 ms
          Mettaton EX                  49 ->  48 ms    76 ->   74 ms
          In the default game:
          Asgore                       67 ->  66 ms   142 ->  141 ms
      - The game and its pictures are the same as 6.43's, with or
        without the 386 options.  Glyde's shots run as native code,
        and turned pictures are set up faster: the ends of their
        rows are worked out instead of searched for, a turn and
        scale used before is found again by its numbers, and a
        magnified picture is drawn a run of pixels at a time.  On an
        8 MB PC with the 386 options 1868 KB are free when the game
        starts (6.43: 1932, 6.41: 1868); every battle tested still
        runs to the end at about the same speed as with 16 MB.

  * Version 6.45 (2026-12-10):
      - Asriel's first fight much faster in the default game, and
        Asgore, Glyde, Asriel's final form and Mettaton EX faster
        without a 387.  At about a 386DX-40's speed, a frame (step,
        draw and show):
                                        with a 387       without a 387
          With the 386 options:
          Asriel's first fight         73 ->  65 ms    93 ->   83 ms
          Glyde                       158 -> 158 ms   189 ->  182 ms
          Asriel's final form          95 ->  95 ms   128 ->  124 ms
          Mettaton EX                  48 ->  48 ms    74 ->   71 ms
          In the default game:
          Asriel's first fight        324 -> 186 ms   361 ->  214 ms
          Asgore                       66 ->  66 ms   141 ->  127 ms
      - The game and its pictures are the same as 6.44's, with or
        without the 386 options.  The walls of Asriel's first fight
        and his see-through afterimages are drawn by faster loops,
        sprites at any size are set up without floating point, and
        colours made from hue, saturation and value are worked out
        in whole numbers without a 387.  On an 8 MB PC 1996 KB are
        free when the game starts, with or without the 386 options
        (6.44: 1868 with them, 1932 without).

  * Version 6.46 (2026-12-10):
      - Asriel's first fight faster again, in the default game and
        with the 386 options.  At about a 386DX-40's speed, a frame
        (step, draw and show):
                                        with a 387       without a 387
          With the 386 options:
          Asriel's first fight         65 ->  63 ms    83 ->   78 ms
          Asriel's final form          96 ->  96 ms   124 ->  122 ms
          In the default game:
          Asriel's first fight        186 -> 164 ms   214 ->  185 ms
      - The game and its pictures are the same as 6.45's, with or
        without the 386 options.  Asriel's walls and his see-through
        afterimages are drawn by faster loops again, the walls'
        strips are worked out in whole numbers without a 387, and
        the turn of each of Asriel's stars is worked out once a
        frame instead of twice.  An 8 MB PC has as much memory free
        as with 6.45 (1996 KB when the game starts).

  * Version 6.47 (2026-12-22):
      - Quicker VGA updates, sprite drawing, collision checks and math
        without a 387. Correcting the DOS stack reservation frees 384 KB.
      - On an emulated 386DX-40 without a 387, with 8 MB and sound off,
        Asriel's final form took 113 ms per frame instead of 165 ms in
        one 120-frame test. Glyde took 142 ms instead of 165 ms.
      - PLAY4 adds an optional 4 MB build. It limits the caches and lets
        CWSDPMI page out inactive code. The -catchup switch adjusts how
        the game skips frames after a slow draw.
      - With sound on a 4 MB emulated 386DX-40, walking in Snowdin ran
        at about 12 displayed frames per second. Glyde and Flowey ran at
        about 6. The same tests on a 486DX2-66 reached 28, 24 and 20.
        The whole game has not been tested on 4 MB.

The rest of this file describes the regular build and applies here too
(except the minimum requirements above).

UNDERTALE for MS-DOS  -  unofficial port runtime
=================================================

This folder contains a DOS runtime (UNDERTAL.EXE) that runs the game data
converted from YOUR OWN copy of UNDERTALE (GAME.DAT, GFX.DAT, SFX.DAT,
MUSIC.DAT, and CREDITS.TXT for the end credits).  Do not distribute these
files - they are the game.

Requirements
------------
  * 486DX2/66 or better (486DX4/100 for smoother play), any Pentium.
    A math co-processor (FPU) is required (486DX/DX2/DX4 or Pentium;
    a 486SX needs a 487 chip).
  * 16 MB RAM minimum, 32 MB recommended.
  * Any VGA card.  A VESA SVGA card (VBE 1.2 or later) adds the
    640x480 mode and, if its BIOS lists it, the fast 320x240 VESA mode.
  * Sound Blaster 2.0 / Pro / 16 or compatible (set BLASTER variable,
    e.g.  SET BLASTER=A220 I5 D1 H5 T6).  No card = no sound.
  * ~120 MB of disk space.
  * MS-DOS 5+ (or Windows 9x DOS box, FreeDOS, DOSBox).  The DPMI host
    (CWSDPMI) is built into UNDERTAL.EXE.

Running
-------
  C:\UNDERTAL> UNDERTAL        play
  C:\UNDERTAL> SETUP           settings menu (video mode, vsync,
                               quality, sound) - saved in UNDERTAL.CFG

Saves are written into the game directory - see "Saves" below.

Saves
-----
  The game saves into its own folder, with DOS names for the PC files:
    file0 .. file9             FILE0 .. FILE9   (file0 is your save)
    undertale.ini              UNDE~E65.INI
    config.ini                 CONFIG.INI       (settings only)
    system_information_962/3   SYST~E15 / SYST~C82
  SAVECONV.EXE converts between the PC version's files and these:
    SAVECONV IMPORT A:\         take a PC save (file0, undertale.ini...)
                                from A:\, e.g. a floppy made on Windows
    SAVECONV EXPORT A:\         write this save with PC file names
    SAVECONV BACKUP             copy the save to SAVEBAK\001, 002, ...
    SAVECONV INFO [dir]         show a save: name, LV, play time, room
    SAVECONV IMPORT SAVEBAK\001 restore a backup
  IMPORT always backs the current save up first.  Plain DOS shows long
  PC names as 8.3 aliases (UNDERT~1.INI); SAVECONV understands those.
  Without long file names EXPORT writes UNDERTAL.INI, SYSINF62 and
  SYSINF63: rename them on the PC to undertale.ini and
  system_information_962 / _963.  In a Windows 95/98 DOS box the real
  long names are used.

Controls
--------
  Arrow keys        move
  Z or Enter        confirm
  X or Shift        cancel
  C or Ctrl         menu
  F1                settings menu: video mode, vsync, quality, sound,
                    sample rate, battle text, and a second page of
                    options for slow PCs - changes apply at once, the game is
                    paused while it is open; they are kept for the next
                    start (LAST.CFG), and "Defaults" saves them in
                    UNDERTAL.CFG or goes back to what it says
  F11               vsync on/off (shown in the top left corner)
  Hold Esc          quit (as in the original)
  Ctrl+Alt+End      emergency exit to DOS

Video modes
-----------
  VGA 320x240      "mode X".  Works on every VGA card.
  SVGA 320x240     VESA mode.  Same picture as VGA, but the frame is
                   copied in one piece instead of four planes: the
                   fastest mode.  Not every VESA BIOS offers 320x240
                   (S3 cards and UNIVBE do); if missing, VGA is used.
  SVGA 640x480     VESA mode.  Battles and other 640x480 screens at
                   full resolution, but 4x the bytes per frame - needs
                   a fast (VLB/PCI) video card and a Pentium.
  EGA 320x200      16 colours, 200 rows (see the top of this file).
  VGA 640x480 16   16 colours at 640x480 (see the top of this file).
  Automatic (default): SVGA 640x480 with the "486 full" quality,
  otherwise SVGA 320x240; without that mode, in this build, a 320x200
  mode (see the top of this file) where the regular build uses VGA
  320x240.

  Vsync (off by default) shows every frame whole, without tearing, by
  flipping between two pages of video memory.  At the normal 30 frames
  per second it costs well under 1 ms per frame.  Toggle it with F11,
  in the F1 menu, in SETUP, or with -vsync / -novsync.  With vsync on
  and the automatic mode (or 320x200), an SVGA mode whose VESA BIOS
  cannot flip pages is replaced by VGA mode X / mode Y, which always
  can (the same picture).
  The video mode can also be changed while playing, in the F1 menu.

  Measured in DOSBox (ms per frame for step + draw + screen copy;
  33 ms = full speed):
                     486DX2-66, 486 profile    Pentium-133, full profile
                     VGA   SVGA320  SVGA640    VGA   SVGA320  SVGA640
  Ruins              14      10       22         5      4        8
  Snowdin            30      26       39        11      9       14
  Waterfall          40      37       45        11     10       13
  battle             33      33       34        12     12       20
  (on a Pentium, the 320x240 modes also draw battles at 320x240)

Quality settings (chosen automatically at start-up)
---------------------------------------------------
  Named for the PC each suits (renamed in round 8: the old "Pentium
  100+" runs well on a 486 with a fast video card).
  386 (fastest)         everything drawn at 320x240, 11 kHz sound,
                        dithered transparency      (was "486")
  486                   everything drawn at 320x240, real transparency
                                                   (was "Pentium 60-90")
  486 full (rooms 2x)   battles and the other 640x480 screens drawn at
                        640x480; the rooms are 320x240 pixel art and are
                        drawn at 320x240 and shown doubled, as before
                                                   (was "Pentium 100+")
  Pentium (all 640x480) new: every room drawn at 640x480 too, as the PC
                        original draws it - nothing doubled.  The
                        heaviest by far: the redrawing of only what
                        changed works at 320x240, so at 640x480 every
                        frame is drawn whole (a 486DX2-66 draws Snowdin
                        at about 3 frames a second); for a fast Pentium.
  On a 320-wide video mode everything is drawn at 320x240 whatever the
  setting.  Automatic: a 386 or 486 gets "386", a Pentium below 100 MHz
  "486", a faster one "486 full".  The detected CPU and the setting are
  printed when the game starts.  Choose one in SETUP, in the F1 menu,
  with  -profile fast | medium | full | full640  (the old names 486, p75
  and pentium still mean fast, medium and full), or override single
  settings with the options below.

Command line options (these override UNDERTAL.CFG)
--------------------------------------------------
  -setup        open the settings menu first
  -checkdata    check the five data files against the installed ones, then
                exit (error level 1 if one is not as installed)
  -mode M       video mode: auto, vga, svga320, svga640, 320x200, 13h,
                modey, vesa200, ega, vga16
  -vga          same as -mode vga
  -vesa         same as -mode svga640
  -vsync        page-flipped vsync on      -novsync   off
  -nolfb        SVGA without the linear frame buffer (banked access).
                The game also tests the LFB when it sets the mode and
                uses banked access if the card does not answer there
  -lores        draw 640x480 rooms (battles) at 320x240 - faster
  -nolores      draw battles at full resolution
  -dither       dithered transparency instead of blending - faster
  -nodither     real alpha blending
  -hires        draw normal rooms at 640x480 too (sharper small text,
                needs a fast Pentium)
  -nosound      disable sound
  -sound        sound on even if UNDERTAL.CFG says sound=off
  -rate N       mixing rate: 22050 (default) or 11025 for slow CPUs
  -skip N       allow up to N skipped frames when the CPU is too slow
                (default 3, 4 on 486; 0 = never skip, game slows down)
  -save DIR     put save files in DIR
  -data DIR     load the .DAT files from DIR
  -listmodes    list the 256-colour VESA modes of the video card

UNDERTAL.CFG
------------
  Plain text, written by SETUP, can be edited by hand:
    video=auto        auto | vga | svga320 | svga640 | 320x200 | 13h |
                      modey | vesa200 | ega | vga16
    hz200=70          70 | 60   (the two VGA 320x200 modes and EGA)
    battletext=font   font | sharp | reduced
    floweyfast=on     on | lite | plain | 386 | off  (the picture of the
                      last Flowey fight: Fast, Lite, Plain, 386 or Exact)
    vsync=off         off | on
    profile=auto      auto | fast | medium | full | full640
                      (386 / 486 / 486 full / Pentium all 640x480;
                      older files: 486, p75, pentium = fast, medium, full)
    sound=auto        auto | off
    rate=auto         auto | 8000 | 11025 | 16000 | 22050
    snow, stilltext, typing, effects, motion: the options for slow PCs
                      (the file's comment lines list their values)
  UNDERTAL.CFG holds the defaults.  LAST.CFG, written by the game, holds
  the settings last changed in it (F1, F11) and is read over UNDERTAL.CFG;
  F1 -> Defaults, or saving in SETUP, deletes it.

Technical notes
---------------
  The original game is a GameMaker:Studio 1.4 program.  UNDERTAL.EXE is
  a re-implementation of the GameMaker runtime: a bytecode interpreter
  for the game's own compiled scripts, an 8-bit software renderer
  (256-colour palette built from the game's art), a Sound Blaster DMA
  mixer (effects as 8-bit PCM, music streamed from disk as IMA ADPCM)
  and the DOS hardware layer.  All game content comes from the converted
  data files.
