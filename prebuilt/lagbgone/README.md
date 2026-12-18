# lagbgone

lagbgone is a Windower 4 addon for Linux that fixes performance, animation and timing issues at high or variable frame rates,
and cutscene hangs.

## Requirements

- Windower 4
- Fully supported: d8vk 1.0, DXVK-Sarek 1.14.1 and 1.15.0, and official DXVK releases up to 3.2.1, except 2.7 and 2.7.1.
- Unsupported versions may still work but some features may be disabled such as particle improvements and the
  haze/blur effect in some spells like fire.
- Windows is not supported for now and may never be.

## Install

Copy the `lagbgone` folder from `prebuilt` into Windower's `addons` folder, then load it in game:

    //lua load lagbgone

## Frame rate

    //lagbgone fps              show the current cap
    //lagbgone fps 60           cap at 60 (default)
    //lagbgone fps N            cap at N
    //lagbgone fps auto         the highest multiple of 60 your PC keeps up with
    //lagbgone fps 0            no cap

## Avatar glow

    //lagbgone glow on          the fixed avatar glow (default)
    //lagbgone glow off         the game's own glow
    //lagbgone glow div N       2, 4 or 8 (default 2). A bigger number looks worse and needs less GPU power
    //lagbgone glow spread N    how far the glow reaches. 0 fits it to your screen (default); a bigger number
                                reaches further
    //lagbgone glow             show the current settings

The glow needs Blur Effects turned on in the game: `/localconfig blureffect on`, or the Blur Effects option in the
game's config menu.

## Cutscenes

NOTE: If you turn `fastcs` on, unload the FastCS addon.

    //lagbgone fastcs on        cutscenes play fast
    //lagbgone fastcs off       cutscenes play at normal speed (default)
    //lagbgone cutscenefps 0    with fastcs on: as fast as your PC runs them (default)
    //lagbgone cutscenefps N    with fastcs on: limited to N fps. 120 is twice normal speed, 240 four times
    //lagbgone cutscenefps off  with fastcs on: limited to your normal frame cap
    //lagbgone fastcs           show the current setting

Fast cutscenes use normal timing and the normal frame cap while a choice window is open. If the choice-window flag
cannot be found, fast cutscenes use normal timing.

## Effect quality

You can tune these for performance. Larger number looks worse but should perform better.

    //lagbgone fx lowres div N  spell particles, 1 to 8 (default 1)
    //lagbgone fx share div N   song rings, spell rings and other effects that bend the screen, 1 to 8 (default 2)

## Saving settings

Settings are saved per character. Add `global` as the last word to save it as the default:

    //lagbgone fps 120 global

Settings are kept in `data/settings.xml` in the addon's folder.

## If something looks wrong

You can turn off each feature with these test commands and then report the spell/effect/location that looks wrong and which feature toggle does it:

    //lagbgone skin off         characters and monsters
    //lagbgone zonebatch off    the zone's scenery
    //lagbgone shadowbatch off  character shadows
    //lagbgone fx haze off      heat haze
    //lagbgone fx share off     song rings, spell rings and other effects that bend the screen
    //lagbgone fx cut off       spell effect sprites

## License

MIT; see `LICENSE`. The license covers lagbgone's own code. Final Fantasy XI and the game data it contains belong to
Square Enix.
