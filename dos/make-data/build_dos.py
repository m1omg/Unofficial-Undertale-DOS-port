"""Build DOS 6.24 data in a private staging directory."""
import time

import export_game
import export_gfx
import export_snd
import gmdata
import mus11


def build_data(source, assets, out, cache):
    compress = export_gfx.gfx_compressor()
    start = time.monotonic()
    game = gmdata.GMData(source)
    print(f"Parsed {source.name} (bytecode {game.gen8.bytecode}) in {time.monotonic() - start:.1f}s")
    gfx = export_game.GfxRegistry()
    for sprite in game.sprites:
        for frame in sprite.frames:
            gfx.id(frame, "spr")
    for background in game.backgrounds:
        gfx.id(background.tex, "bg")
    for font in game.fonts:
        gfx.id(font.tex, "font")

    music = export_snd.music_sources(game, assets)
    pages = export_gfx.Pages(game)
    palette = export_gfx.build_palette(game, pages, gfx.items)
    palette_blob = export_gfx.palette_blob(palette)
    export_gfx.write_gfx_dat(game, pages, gfx, palette, out / "GFX.DAT", compress)
    meta = export_snd.export_sounds(game, music, out / "SFX.DAT", out / "MUSIC.DAT",
                                    cache, sfx_rate=22050, mus_rate=22050)
    export_game.write_game_dat(game, out / "GAME.DAT", gfx, meta, palette_blob,
                               keep_ja=False, code_page=2048)
    mus11.write_music11(game, music, out / "MUSIC11.DAT", cache)
    print(f"Conversion took {time.monotonic() - start:.1f}s")
