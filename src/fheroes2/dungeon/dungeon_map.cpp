/***************************************************************************
 *   fheroes2: https://github.com/ihhub/fheroes2                           *
 *   Copyright (C) 2026                                                    *
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 *   This program is distributed in the hope that it will be useful,       *
 *   but WITHOUT ANY WARRANTY; without even the implied warranty of        *
 *   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the         *
 *   GNU General Public License for more details.                          *
 *                                                                         *
 *   You should have received a copy of the GNU General Public License     *
 *   along with this program; if not, write to the                         *
 *   Free Software Foundation, Inc.,                                       *
 *   59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.             *
 ***************************************************************************/

#include "dungeon_map.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include "dungeon_enemies.h"
#include "dungeon_items.h"
#include "monster.h"
#include "rand.h"

namespace
{
    using namespace Dungeon;

    constexpr int32_t mapWidth{ 42 };
    constexpr int32_t mapHeight{ 34 };

    // ---------------------------------------------------------------- Pictures of rooms

    // Everything is flipped and rotated at random. Doors are added later to the borders of the picture.
    //
    //   .  floor                      #  pillar                     (space)  rock
    //   ~  deep water                 o  chasm                      f  fire pit
    //   ^  spikes that are always up  1 2  spikes that go up and down in turns
    //   e  floor, an enemy likes it   *  floor, a good place for loot   x  floor that stays empty
    //   a  artifact                   c  goods of a shop
    //   H  the place of the hero      >  stairs                     B  boss
    //   $  loot which is not easy to reach: nothing important is there
    //   =  crumbling floor            %  cracked wall               K  powder keg
    //   -  floor without any doors near it
    //   I  idol    C  cage    S  statue    R  scroll    F  melting pot

    enum class Taste : uint8_t
    {
        ANY,
        // Those who push or fly are more dangerous here.
        CHASM,
        SHOOTERS,
        // Many weak enemies.
        SWARM,
        // A few strong ones.
        STRONG
    };

    enum : uint8_t
    {
        IN_CRYPT = 1,
        IN_WARRENS = 2,
        IN_FURNACE = 4,
        ANYWHERE = 7
    };

    struct RoomTemplate
    {
        RoomType type{ RoomType::NORMAL };
        uint8_t themes{ ANYWHERE };
        Taste taste{ Taste::ANY };
        std::vector<const char *> rows;
    };

    const std::vector<RoomTemplate> & getTemplates()
    {
        static const std::vector<RoomTemplate>
            templates{ // ------------------------------------------------ Crypt

                       // One narrow bridge: somebody is going to fly down.
                       { RoomType::NORMAL,
                         IN_CRYPT | IN_FURNACE,
                         Taste::CHASM,
                         { "..ooooo..", ".eooooo..", "..ooooo..", "....e....", "..ooooo..", "*.oooooe.", "..ooooo.." } },
                       // Treasures at the end of spiked corridors.
                       { RoomType::NORMAL, IN_CRYPT, Taste::ANY, { "...........", "####.e.####", "#*12...21*#", "####.e.####", "..........." } },
                       // Hide from arrows behind the columns.
                       { RoomType::NORMAL,
                         IN_CRYPT,
                         Taste::SHOOTERS,
                         { ".........", ".#..e..#.", ".........", "...#.#...", ".e..*..e.", "...#.#...", ".........", ".#..e..#.", "........." } },
                       // Rows of tombs with ambushes between them.
                       { RoomType::NORMAL,
                         IN_CRYPT,
                         Taste::SWARM,
                         { "...........", ".###.#.###.", ".e...#...e.", ".###.*.###.", ".e...#...e.", ".###.#.###.", "..........." } },
                       // The floor has fallen in: push them down.
                       { RoomType::NORMAL, IN_CRYPT, Taste::CHASM, { ".........", ".oo...oo.", ".oo.e.oo.", "..e.*.e..", ".oo.e.oo.", ".oo...oo.", "........." } },
                       // Are you greedy enough to step on this plank?
                       { RoomType::NORMAL, IN_CRYPT, Taste::CHASM, { ".........", ".ooooooo.", ".ooo*ooo.", ".ooo.ooo.", ".ooo.ooo.", "...e.e...", "........." } },
                       // A crossroads.
                       { RoomType::NORMAL,
                         IN_CRYPT | IN_WARRENS,
                         Taste::ANY,
                         { "   ...   ", "   .e.   ", "   ...   ", "...^.^...", ".e..*..e.", "...^.^...", "   ...   ", "   .e.   ", "   ...   " } },
                       // Run through the spikes or go around and fight.
                       { RoomType::NORMAL, IN_CRYPT, Taste::ANY, { "...12.21...", "...12*21..e", "...#####...", ".e.........", ".......e..." } },

                       // ------------------------------------------------ Warrens

                       // A den full of small beasts.
                       { RoomType::NORMAL, IN_WARRENS, Taste::SWARM, { "  .....  ", " ...e... ", ".........", "..e.*.e..", ".........", " ...e... ", "   ...   " } },
                       // A stream with a ford: throw them into water, it is a good place for lightning.
                       { RoomType::NORMAL, IN_WARRENS, Taste::ANY, { "...~~.....", ".e.~~...e.", "...~~~....", "..........", ".....~~...", ".e...~~.*.", ".....~~..." } },
                       // Stakes: push them, do not let them push you.
                       { RoomType::NORMAL,
                         IN_WARRENS,
                         Taste::STRONG,
                         { "...........", "..^^^.^^^..", "..^..e..^..", "..e..*..e..", "..^..e..^..", "..^^^.^^^..", "..........." } },
                       // Two bridges, an enemy on each.
                       { RoomType::NORMAL,
                         IN_WARRENS,
                         Taste::CHASM,
                         { "..ooooooo..", "......e....", "..ooooooo*.", ".eooooooo..", "..ooooooo..", "....e......", "..ooooooo.." } },
                       // Hold the narrow place and they will come one by one.
                       { RoomType::NORMAL,
                         IN_WARRENS | IN_CRYPT,
                         Taste::SWARM,
                         { "....   ....", ".e...#...e.", ".....#.....", ".*.......*.", ".....#.....", ".e...#...e.", "....   ...." } },
                       // A peninsula in a pond.
                       { RoomType::NORMAL, IN_WARRENS, Taste::STRONG, { ".........", ".~~~.~~~.", ".~~.e.~~.", ".~e.*.e~.", ".~~.e.~~.", ".~~~.~~~.", "........." } },
                       // A palisade with shooters behind it.
                       { RoomType::NORMAL,
                         IN_WARRENS,
                         Taste::SHOOTERS,
                         { "....^.....", "....^...e.", "....^..e..", "..........", "....^..e..", ".*..^...e.", "....^....." } },
                       // They wait around the corner.
                       { RoomType::NORMAL,
                         IN_WARRENS | IN_CRYPT,
                         Taste::ANY,
                         { ".....    ", "..e..    ", ".....    ", ".....    ", "....^....", ".........", "......e..", ".*......e", "........." } },
                       // A pit in the middle, everyone runs around it.
                       { RoomType::NORMAL, IN_WARRENS, Taste::CHASM, { ".........", ".ooo.ooo.", ".o..e..o.", ".e..*..e.", ".o..e..o.", ".ooo.ooo.", "........." } },

                       // ------------------------------------------------ Furnace

                       // Four fire pits.
                       { RoomType::NORMAL, IN_FURNACE, Taste::STRONG, { ".........", ".ff...ff.", ".ff.e.ff.", "..e.*.e..", ".ff.e.ff.", ".ff...ff.", "........." } },
                       // A chessboard of blades: catch the rhythm and nothing touches you.
                       { RoomType::NORMAL, IN_FURNACE, Taste::ANY, { ".....e.....", "..1212121..", ".e212*212e.", "..1212121..", ".....e....." } },
                       // A forge between basins of water.
                       { RoomType::NORMAL, IN_FURNACE, Taste::STRONG, { "~.......~", "..e...e..", "...fff...", "...f#f...", "...fff...", "..e...e..", "~...*...~" } },
                       // A burning bridge: dance between the flames.
                       { RoomType::NORMAL, IN_FURNACE, Taste::CHASM, { "..ooooooo..", ".eooooooo*.", "...f...f...", ".....f.....", "..oooooooe.", "..ooooooo.." } },
                       // A melting pot.
                       { RoomType::NORMAL,
                         IN_FURNACE,
                         Taste::CHASM,
                         { "   ...   ", "   .e.   ", "  .....  ", "...ooo...", ".e.ooo.e.", "...ooo...", "  ..*..  ", "   .e.   ", "   ...   " } },
                       // A cooling channel between two rows of flames.
                       { RoomType::NORMAL,
                         IN_FURNACE,
                         Taste::ANY,
                         { "...........", "..f.f.f.f..", ".e.......e.", "~~~.~~~.~~~", ".e.......e.", "..f.f.f.f..", ".....*....." } },
                       // A roost of winged creatures.
                       { RoomType::NORMAL,
                         IN_FURNACE | IN_CRYPT,
                         Taste::CHASM,
                         { "....ooo....", ".#..ooo..#.", "....ooo....", "..e..*..e..", "....ooo....", ".#..ooo..#.", "....ooo...." } },
                       // A quick way through the blades or a slow way through the flames.
                       { RoomType::NORMAL, IN_FURNACE, Taste::SHOOTERS, { "...#####...", "...12*21.e.", "...#####...", "...........", ".e.f.f.f.e.", "..........." } },

                       // ------------------------------------------------ Everywhere

                       { RoomType::NORMAL, ANYWHERE, Taste::SHOOTERS, { ".......", ".#.#.#.", "...e...", ".#.*.#.", "..e.e..", ".#.#.#.", "......." } },
                       { RoomType::NORMAL, ANYWHERE, Taste::SWARM, { ".......", ".e#.#e.", "...*...", ".e#.#e.", "......." } },
                       { RoomType::NORMAL, ANYWHERE, Taste::STRONG, { ".....", ".e.e.", "..#..", ".e*..", "....." } },

                       // ------------------------------------------------ Rooms where the place is a weapon

                       // Powder in every corner: fight close to it or use it first.
                       { RoomType::NORMAL, ANYWHERE, Taste::SWARM, { ".........", ".K.e.e.K.", ".........", "..#.*.#..", ".........", ".K.e.e.K.", "........." } },
                       // One spark is enough for all of them.
                       { RoomType::NORMAL,
                         IN_CRYPT | IN_FURNACE,
                         Taste::SWARM,
                         { "...........", ".e.......e.", "..K..K..K..", "....e.e....", "..K..K..K..", ".e...*...e.", "..........." } },
                       // Somebody has walled up a treasure and forgotten the powder.
                       { RoomType::NORMAL, ANYWHERE, Taste::ANY, { ".........", "..e###.e.", "...%$#...", ".eK###...", "....*..e.", "........." } },
                       // Three gates of blades, or the long way around.
                       { RoomType::NORMAL,
                         IN_CRYPT | IN_FURNACE,
                         Taste::ANY,
                         { "...1.2.1...", ".e.1.2.1.e.", "...1.2.1.*.", "...1.2.1...", ".e.1.2.1.e.", "..........." } },
                       // A snail: there is only one way in and one way out.
                       { RoomType::NORMAL,
                         IN_CRYPT | IN_WARRENS,
                         Taste::SWARM,
                         { ".......#.", ".#####.#.", ".#...#.#.", ".#.#*#.#.", ".#.###.#.", ".#e.e..#.", ".#######.", "........." } },
                       // Holes everywhere: every push counts.
                       { RoomType::NORMAL,
                         IN_CRYPT | IN_WARRENS,
                         Taste::CHASM,
                         { ".........", ".o.o.o.o.", "...e.....", ".o.o.o.o.", ".....*.e.", ".o.o.o.o.", ".e.......", ".o.o.o.o.", "........." } },
                       // The bridges hold only once.
                       { RoomType::NORMAL,
                         ANYWHERE,
                         Taste::CHASM,
                         { "....ooo....", ".e..===..e.", "....ooo....", "....ooo....", ".*..===..e.", "....ooo....", "..........." } },
                       // A swamp with narrow paths.
                       { RoomType::NORMAL,
                         IN_WARRENS,
                         Taste::SWARM,
                         { "...........", ".e~~...~~e.", ".~~.....~~.", "..~.#*#.~..", ".~~.....~~.", ".e~~...~~e.", "..........." } },
                       // Stay in the middle, throw them to the walls.
                       { RoomType::NORMAL,
                         IN_WARRENS | IN_CRYPT,
                         Taste::STRONG,
                         { "^^^...^^^", "^...e...^", "^.......^", "..e.*.e..", "^.......^", "^...e...^", "^^^...^^^" } },
                       // A keg is stuck in the only window of this wall.
                       { RoomType::NORMAL, ANYWHERE, Taste::SHOOTERS, { ".....#.....", ".e...#...e.", ".....K.....", ".*...#...e.", ".....#.....", "..........." } },
                       // Flames divide it into four parts.
                       { RoomType::NORMAL,
                         IN_FURNACE,
                         Taste::SHOOTERS,
                         { ".....f.....", ".e...f...e.", "...........", "fff..*..fff", "...........", ".e...f...e.", ".....f....." } },
                       // Two bridges over a river of fire. There is something in the fire.
                       { RoomType::NORMAL,
                         IN_FURNACE,
                         Taste::CHASM,
                         { "...........", ".e.....e...", "ff.fffff.ff", "ff.ff$ff.ff", "ff.fffff.ff", "....e...e..", "..*........" } },
                       // A mill: the blades turn around the middle.
                       { RoomType::NORMAL,
                         IN_FURNACE,
                         Taste::ANY,
                         { ".........", ".121.121.", ".2#...#2.", ".1..e..1.", "...e*e...", ".1..e..1.", ".2#...#2.", ".121.121.", "........." } },
                       // Old columns: an explosion turns the cover into dust.
                       { RoomType::NORMAL, IN_CRYPT, Taste::SHOOTERS, { ".........", ".#.%.#.%.", "..e...e..", ".%.#*#.#.", "..e...e..", ".#.%.#.%.", "........." } },
                       // Archers behind a crack in the floor.
                       { RoomType::NORMAL, ANYWHERE, Taste::SHOOTERS, { "...........", "....*......", "..ooo.ooo..", "...e...e...", "..........." } },
                       // Walled up graves. The powder stands next to them.
                       { RoomType::NORMAL, IN_CRYPT | IN_WARRENS, Taste::STRONG, { "#$#.....#$#", "#%#..e..#%#", "..K.....K..", "..e..*..e..", "..........." } },
                       // Teeth in the walls.
                       { RoomType::NORMAL,
                         IN_WARRENS | IN_FURNACE,
                         Taste::SWARM,
                         { "^.^.^.^.^", ".........", "..e...e..", "....*....", "..e...e..", ".........", "^.^.^.^.^" } },
                       // The fight itself destroys this place.
                       { RoomType::NORMAL, ANYWHERE, Taste::CHASM, { ".........", ".==o.o==.", ".==o.o==.", ".e..*..e.", ".==o.o==.", ".==o.o==.", "........." } },
                       // Powder on the edge.
                       { RoomType::NORMAL,
                         IN_FURNACE | IN_WARRENS,
                         Taste::CHASM,
                         { ".........", ".K.ooo.K.", "...ooo...", ".e..*..e.", "...ooo...", ".K.ooo.K.", "........." } },
                       // A cooling pond with a burning shore.
                       { RoomType::NORMAL, IN_FURNACE, Taste::STRONG, { ".........", ".f~~.~~f.", ".~~.e.~~.", ".~e.*.e~.", ".~~.e.~~.", ".f~~.~~f.", "........." } },

                       // ------------------------------------------------ Arenas

                       // Powder for those who are quick enough.
                       { RoomType::ARENA,
                         ANYWHERE,
                         Taste::ANY,
                         { ".........", ".K.....K.", "...#.#...", "..e...e..", "....x....", "..e...e..", "...#.#...", ".K.....K.", "........." } },
                       // Nobody can run in circles here for a long time.
                       { RoomType::ARENA,
                         ANYWHERE,
                         Taste::ANY,
                         { "...........", "..==...==..", "..==.e.==..", ".e...x...e.", "..==.e.==..", "..==...==..", "..........." } },

                       { RoomType::ARENA,
                         ANYWHERE,
                         Taste::ANY,
                         { ".........", ".........", "..#...#..", "....e....", "..e.x.e..", "....e....", "..#...#..", ".........", "........." } },
                       { RoomType::ARENA,
                         ANYWHERE,
                         Taste::ANY,
                         { "  .......  ", " ....e.... ", "...........", "...#...#...", ".e...x...e.", "...#...#...", "...........", " ....e.... ", "  .......  " } },
                       { RoomType::ARENA,
                         IN_CRYPT,
                         Taste::ANY,
                         { "..^.....^..", ".....e.....", "..#.....#..", "..e.....e..", "..#.....#..", ".....e.....", "..^.....^.." } },
                       { RoomType::ARENA,
                         IN_CRYPT,
                         Taste::ANY,
                         { "...........", "..e.....e..", ".....#.....", "..12...21..", "..21...12..", ".....#.....", "..e.....e..", "..........." } },
                       { RoomType::ARENA,
                         IN_WARRENS,
                         Taste::ANY,
                         { "...~~~...", "..e...e..", ".........", "~...#...~", "~..###..~", "~...#...~", ".........", "..e...e..", "...~~~..." } },
                       { RoomType::ARENA,
                         IN_WARRENS,
                         Taste::ANY,
                         { "...........", ".^..e.e..^.", "...........", "...e.#.e...", "...........", ".^..e.e..^.", "..........." } },
                       { RoomType::ARENA,
                         IN_FURNACE,
                         Taste::ANY,
                         { "...........", ".f..e.e..f.", "...........", "~~...f...~~", "...........", ".f..e.e..f.", "..........." } },
                       { RoomType::ARENA,
                         IN_FURNACE,
                         Taste::ANY,
                         { ".........", ".#.....#.", "..e...e..", "...1.2...", "....f....", "...2.1...", "..e...e..", ".#.....#.", "........." } },

                       // ------------------------------------------------ Bosses

                       { RoomType::BOSS,
                         IN_CRYPT,
                         Taste::ANY,
                         { ".............", ".............", "..##.....##..", "..#.......#..", ".............", "......B......", ".............", "..#.......#..",
                           "..##.....##..", ".............", "............." } },
                       { RoomType::BOSS,
                         IN_CRYPT,
                         Taste::ANY,
                         { "^...........^", ".............", "...#.....#...", ".............", ".............", "..#...B...#..", ".............", ".............",
                           "...#.....#...", ".............", "^...........^" } },
                       { RoomType::BOSS,
                         IN_WARRENS,
                         Taste::ANY,
                         { "  .........  ", " ........... ", "...~~...^^...", "...~.....^...", ".............", "......B......", ".............", "...^.....~...",
                           "...^^...~~...", " ........... ", "  .........  " } },
                       { RoomType::BOSS,
                         IN_WARRENS,
                         Taste::ANY,
                         { ".............", "..#.......#..", ".............", "....~~.~~....", "...~.....~...", "......B......", "...~.....~...", "....~~.~~....",
                           ".............", "..#.......#..", "............." } },
                       { RoomType::BOSS,
                         IN_FURNACE,
                         Taste::ANY,
                         { "~...........~", ".............", "..ff.....ff..", "..f.......f..", "......#......", "....#.B.#....", "......#......", "..f.......f..",
                           "..ff.....ff..", ".............", "~...........~" } },
                       { RoomType::BOSS,
                         IN_FURNACE,
                         Taste::ANY,
                         { ".............", ".............", "...#.....#...", "..#f.....f#..", ".............", "~~....B....~~", ".............", "..#f.....f#..",
                           "...#.....#...", ".............", "............." } },

                       // ------------------------------------------------ Quiet rooms

                       { RoomType::START, ANYWHERE, Taste::ANY, { ".......", ".......", ".a.H.a.", ".......", "......." } },
                       { RoomType::START, ANYWHERE, Taste::ANY, { ".....", ".a.a.", "..H..", ".....", "....." } },
                       { RoomType::START, ANYWHERE, Taste::ANY, { " ..... ", ".#...#.", ".a.H.a.", ".#...#.", " ..... " } },

                       { RoomType::STAIRS, ANYWHERE, Taste::ANY, { ".....", ".#e#.", ".e>e.", ".#.#.", "....." } },
                       { RoomType::STAIRS, ANYWHERE, Taste::ANY, { ".......", ".#.e.#.", ".e.>.e.", ".#...#.", "......." } },
                       { RoomType::STAIRS, ANYWHERE, Taste::ANY, { "......", ".e..e.", "..#>#.", "..###.", "......" } },

                       { RoomType::TREASURE, ANYWHERE, Taste::ANY, { ".......", ".a.a.a.", ".#...#.", "......." } },
                       { RoomType::TREASURE, ANYWHERE, Taste::ANY, { "  ...  ", ".......", ".a.a.a.", ".......", "  ...  " } },
                       { RoomType::TREASURE, ANYWHERE, Taste::ANY, { "~...~", ".a.a.", "..#..", "..a..", "~...~" } },

                       { RoomType::SHOP, ANYWHERE, Taste::ANY, { ".......", ".a.a.a.", ".......", ".c.c.c.", "......." } },
                       { RoomType::SHOP, ANYWHERE, Taste::ANY, { ".......", ".#a.a#.", "...a...", ".c.c.c.", "......." } },

                       { RoomType::SHOP, ANYWHERE, Taste::ANY, { " ..... ", ".a.#.c.", ".a...c.", ".a.#.c.", " ..... " } },
                       { RoomType::TREASURE, ANYWHERE, Taste::ANY, { ".....", ".#a#.", ".a.a.", ".#.#.", "....." } },

                       { RoomType::VAULT, ANYWHERE, Taste::ANY, { "*...*", ".a.a.", ".....", " ... " } },
                       { RoomType::VAULT, ANYWHERE, Taste::ANY, { "  .  ", ".a.a.", "..#..", "*...*" } },

                       { RoomType::ALTAR, ANYWHERE, Taste::ANY, { "^...^", ".....", ".a.a.", ".....", "^...^" } },
                       { RoomType::ALTAR, ANYWHERE, Taste::ANY, { " ... ", ".#.#.", ".a.a.", ".#.#.", " ... " } },

                       // ------------------------------------------------ Special rooms

                       { RoomType::GAMBLING, ANYWHERE, Taste::ANY, { ".......", ".#...#.", "...I...", ".#...#.", "......." } },
                       { RoomType::GAMBLING, ANYWHERE, Taste::ANY, { "~.#I#.~", ".......", ".......", "~.....~" } },
                       { RoomType::CURSE, ANYWHERE, Taste::ANY, { ".......", ".^^.^^.", ".^...^.", "...*...", ".^...^.", ".^^.^^.", "......." } },
                       { RoomType::CURSE, ANYWHERE, Taste::ANY, { ".........", ".#.#.#.#.", "....*....", ".#.#.#.#.", "........." } },
                       { RoomType::PRISON, ANYWHERE, Taste::STRONG, { "#C#...#C#", ".........", "..e...e..", "....*....", ".#.....#.", "....e...." } },
                       { RoomType::PRISON, ANYWHERE, Taste::STRONG, { "..#C#C#..", ".........", "...e.e...", ".#.....#.", "...e.*...", "........." } },
                       { RoomType::DUEL,
                         ANYWHERE,
                         Taste::ANY,
                         { ".........", ".#.....#.", "....S....", ".........", "...a.a...", ".........", ".#.....#.", "........." } },
                       { RoomType::DUEL, ANYWHERE, Taste::ANY, { "...........", "..#.....#..", "..a..S..a..", "..#.....#..", "...........", "..........." } },
                       { RoomType::CRUMBLING, ANYWHERE, Taste::ANY, { ".........", ".=======.", ".=*===*=.", ".===a===.", ".=*===*=.", ".=======.", "........." } },
                       { RoomType::CRUMBLING,
                         ANYWHERE,
                         Taste::ANY,
                         { "...........", ".==oo=oo==.", ".=*o===o*=.", ".o===a===o.", ".=*o===o*=.", ".==oo=oo==.", "..........." } },
                       { RoomType::LIBRARY, ANYWHERE, Taste::ANY, { "#.....#", "..R.R..", ".......", "...R...", "#.....#" } },
                       { RoomType::LIBRARY, ANYWHERE, Taste::ANY, { ".#.#.#.", ".R.R.R.", ".......", "......." } },
                       { RoomType::FORGE, ANYWHERE, Taste::ANY, { ".......", ".f...f.", "...F...", ".f...f.", "......." } },
                       { RoomType::FORGE, ANYWHERE, Taste::ANY, { "  ...  ", ".#...#.", "...F...", ".#...#.", "  ...  " } },

                       // ------------------------------------------------ Trials: the hero takes an artifact and something happens

                       // Two steps through the blades, a safe place, and again.
                       { RoomType::BLADES,
                         ANYWHERE,
                         Taste::ANY,
                         { "....##########", "....11-22-11--", "....11-22-11a-", "....11-22-11a-", "....11-22-11--", "....##########" } },
                       // Around the corner.
                       { RoomType::BLADES,
                         ANYWHERE,
                         Taste::ANY,
                         { ".....#--a--a", ".....#------", ".....####11#", ".....####11#", ".....#---22-", ".....2211---", ".....2211---" } },
                       // Three walls stand in the way back.
                       { RoomType::COLLAPSE, ANYWHERE, Taste::ANY, { "...---#--------", "...---#------a-", "...---#---#----", "...-------#--a-", "...-------#----" } },
                       { RoomType::COLLAPSE, ANYWHERE, Taste::ANY, { "...-------#--a-", "...--##---#----", "...--##--------", "...--##---#----", "...-------#--a-" } },
                       { RoomType::FLAMES,
                         ANYWHERE,
                         Taste::ANY,
                         { "...........", "...........", "...........", "...a...a...", "...........", "...........", "..........." } },
                       { RoomType::FLAMES,
                         ANYWHERE,
                         Taste::ANY,
                         { ".........", ".........", ".........", "..a...a..", ".........", ".........", ".........", "........." } },
                       { RoomType::SIEGE,
                         ANYWHERE,
                         Taste::ANY,
                         { "...........", "..#.....#..", "...........", "....a.a....", "...........", "..#.....#..", "..........." } },
                       { RoomType::SIEGE,
                         ANYWHERE,
                         Taste::ANY,
                         { " ......... ", "...........", "..K.....K..", "....a.a....", "..K.....K..", "...........", " ......... " } },

                       { RoomType::SECRET, ANYWHERE, Taste::ANY, { "...", "*.*", "..." } },
                       { RoomType::SECRET, ANYWHERE, Taste::ANY, { "....", ".**." } },
                       { RoomType::SECRET, ANYWHERE, Taste::ANY, { " . ", "...", "***" } } };

        return templates;
    }

    // Behind the boss.
    const RoomTemplate & getExitTemplate()
    {
        static const RoomTemplate exitTemplate{ RoomType::STAIRS, ANYWHERE, Taste::ANY, { "*.*", ".>.", "..." } };
        return exitTemplate;
    }

    bool isMonsterOneOf( const int32_t monsterId, const std::initializer_list<int32_t> & list )
    {
        return std::find( list.begin(), list.end(), monsterId ) != list.end();
    }

    // How well this group fits into a room with the given taste.
    int32_t getGroupScore( const std::vector<int32_t> & group, const Taste taste )
    {
        int32_t score = 0;

        for ( const int32_t kind : group ) {
            const EnemyInfo & info = getEnemy( kind );

            switch ( taste ) {
            case Taste::CHASM:
                if ( info.isFlying || info.isHeavy ) {
                    score += 2;
                }
                break;
            case Taste::SHOOTERS:
                if ( isMonsterOneOf( info.monsterId, { Monster::ARCHER, Monster::RANGER, Monster::ORC, Monster::ORC_CHIEF, Monster::ELF, Monster::GRAND_ELF,
                                                       Monster::HALFLING, Monster::CENTAUR, Monster::LICH, Monster::POWER_LICH, Monster::MAGE, Monster::ARCHMAGE,
                                                       Monster::DRUID, Monster::GREATER_DRUID, Monster::TROLL, Monster::WAR_TROLL, Monster::TITAN } ) ) {
                    score += 2;
                }
                break;
            case Taste::SWARM:
                ++score;
                break;
            case Taste::STRONG:
                --score;
                break;
            default:
                break;
            }
        }

        return score;
    }

    // ---------------------------------------------------------------- Shape of a room: a template after flips and rotations

    struct Shape
    {
        int32_t width{ 0 };
        int32_t height{ 0 };
        std::string tiles;
        // Tiles which are connected with each other without any danger. Doors can only lead there.
        std::vector<bool> isSafe;

        size_t getIndex( const Pos & pos ) const
        {
            return static_cast<size_t>( pos.y ) * static_cast<size_t>( width ) + static_cast<size_t>( pos.x );
        }

        bool isInside( const Pos & pos ) const
        {
            return pos.x >= 0 && pos.y >= 0 && pos.x < width && pos.y < height;
        }

        char at( const Pos & pos ) const
        {
            return tiles[getIndex( pos )];
        }
    };

    bool isHarmless( const char tile )
    {
        return tile == '.' || tile == 'e' || tile == 'x' || tile == '*' || tile == 'H' || tile == 'B';
    }

    Shape makeShape( const RoomTemplate & info, World & world )
    {
        const int32_t rowCount = static_cast<int32_t>( info.rows.size() );
        const int32_t columnCount = static_cast<int32_t>( std::string( info.rows.front() ).size() );

        const bool isTransposed = world.chance( 50 );
        const bool isFlippedX = world.chance( 50 );
        const bool isFlippedY = world.chance( 50 );

        Shape shape;
        shape.width = isTransposed ? rowCount : columnCount;
        shape.height = isTransposed ? columnCount : rowCount;
        shape.tiles.reserve( static_cast<size_t>( shape.width ) * static_cast<size_t>( shape.height ) );

        for ( int32_t y = 0; y < shape.height; ++y ) {
            for ( int32_t x = 0; x < shape.width; ++x ) {
                int32_t row = isTransposed ? x : y;
                int32_t column = isTransposed ? y : x;
                if ( isFlippedY ) {
                    row = rowCount - 1 - row;
                }
                if ( isFlippedX ) {
                    column = columnCount - 1 - column;
                }

                shape.tiles.push_back( info.rows[static_cast<size_t>( row )][column] );
            }
        }

        // Find the biggest connected area.
        std::vector<int32_t> areas( shape.tiles.size(), 0 );
        int32_t areaCount = 0;
        int32_t bestArea = 0;
        size_t bestSize = 0;

        for ( int32_t y = 0; y < shape.height; ++y ) {
            for ( int32_t x = 0; x < shape.width; ++x ) {
                const Pos first{ x, y };
                if ( !isHarmless( shape.at( first ) ) || areas[shape.getIndex( first )] != 0 ) {
                    continue;
                }

                ++areaCount;
                std::vector<Pos> queue{ first };
                areas[shape.getIndex( first )] = areaCount;

                for ( size_t i = 0; i < queue.size(); ++i ) {
                    for ( const Pos & direction : directions4 ) {
                        const Pos next = queue[i] + direction;
                        if ( shape.isInside( next ) && isHarmless( shape.at( next ) ) && areas[shape.getIndex( next )] == 0 ) {
                            areas[shape.getIndex( next )] = areaCount;
                            queue.push_back( next );
                        }
                    }
                }

                if ( queue.size() > bestSize ) {
                    bestSize = queue.size();
                    bestArea = areaCount;
                }
            }
        }

        shape.isSafe.resize( shape.tiles.size() );
        for ( size_t i = 0; i < areas.size(); ++i ) {
            shape.isSafe[i] = ( areas[i] == bestArea );
        }

        return shape;
    }

    // ---------------------------------------------------------------- Layout: rooms and passages between them

    enum class Gate : uint8_t
    {
        OPEN,
        LOCKED,
        CRACKED
    };

    struct Node
    {
        RoomType type{ RoomType::NORMAL };
        Taste taste{ Taste::ANY };
        Shape shape;
        Pos pos;
        // Indices of other rooms.
        std::vector<size_t> links;
        std::vector<Pos> doors;
        // Number of rooms between this one and the start.
        int32_t distance{ 0 };

        bool contains( const Pos & point ) const
        {
            return shape.isInside( point - pos );
        }
    };

    struct Passage
    {
        std::vector<Pos> tiles;
        Gate gate{ Gate::OPEN };
        // There is another way, so this one can be dangerous.
        bool isShortcut{ false };
    };

    struct Plan
    {
        // The first rooms make a chain from the start, others are its branches.
        std::vector<RoomType> hubs;
        size_t chainLength{ 0 };
        std::vector<RoomType> leaves;
        bool hasBoss{ false };
    };

    Plan makePlan( World & world )
    {
        const int32_t depth = world.depth;

        Plan plan;
        plan.hasBoss = getBossKind( depth ) >= 0;

        const auto isUsed = [&world]( const RoomType type ) { return ( world.usedRooms & ( 1U << static_cast<uint32_t>( type ) ) ) != 0; };

        // Artifacts are special: there are only two or three of them on every floor for the hero, and he has to do something for them.
        std::vector<RoomType> trials{ RoomType::ARENA, RoomType::FLAMES, RoomType::SIEGE };
        if ( depth < 5 ) {
            // The blades are too fast on the last floors.
            trials.push_back( RoomType::BLADES );
        }
        if ( !plan.hasBoss ) {
            // The hero must not jump over a boss.
            trials.push_back( RoomType::CRUMBLING );
            trials.push_back( RoomType::COLLAPSE );
        }
        if ( depth > 1 ) {
            trials.push_back( RoomType::CURSE );
            trials.push_back( RoomType::DUEL );
        }
        trials.erase( std::remove_if( trials.begin(), trials.end(), isUsed ), trials.end() );
        const RoomType trial = trials.empty() ? RoomType::ARENA : Rand::GetWithGen( trials, world.generator() );
        if ( trial != RoomType::ARENA ) {
            plan.leaves.push_back( trial );
        }

        if ( depth == 1 ) {
            plan.leaves.push_back( RoomType::TREASURE );
        }
        else if ( world.chance( plan.hasBoss ? 75 : 35 ) ) {
            plan.leaves.push_back( RoomType::SHOP );
        }
        else if ( world.chance( 15 ) ) {
            plan.leaves.push_back( RoomType::TREASURE );
        }

        // A price, a key or a bomb is needed here. All of them are different.
        std::vector<RoomType> extras{ RoomType::VAULT, RoomType::ALTAR, RoomType::SECRET };
        Rand::ShuffleWithGen( extras, world.generator() );
        std::stable_partition( extras.begin(), extras.end(), [&isUsed]( const RoomType type ) { return !isUsed( type ); } );
        const bool hasExtra = depth > 1 && depth < floorCount && world.chance( 50 );
        if ( hasExtra ) {
            plan.leaves.push_back( extras.front() );
        }

        // Something without artifacts.
        std::vector<RoomType> specials{ RoomType::PRISON, RoomType::LIBRARY };
        if ( depth > 1 ) {
            specials.push_back( RoomType::GAMBLING );
        }
        if ( std::count_if( world.items.begin(), world.items.end(), []( const OwnedItem & item ) { return getItem( item.itemId ).rarity == Rarity::COMMON; } ) >= 3 ) {
            specials.push_back( RoomType::FORGE );
        }
        specials.erase( std::remove_if( specials.begin(), specials.end(), isUsed ), specials.end() );
        if ( !specials.empty() && ( !hasExtra || world.chance( 50 ) ) ) {
            plan.leaves.push_back( Rand::GetWithGen( specials, world.generator() ) );
        }

        size_t hubCount = plan.hasBoss ? 4 : 5;
        if ( plan.leaves.size() < 3 ) {
            ++hubCount;
        }

        plan.hubs.assign( hubCount, RoomType::NORMAL );
        plan.chainLength = 3;

        // The first room after the start is never an arena.
        if ( trial == RoomType::ARENA ) {
            plan.hubs[static_cast<size_t>( world.random( 1, static_cast<int32_t>( plan.chainLength ) ) )] = RoomType::ARENA;
        }

        return plan;
    }

    class Layout
    {
    public:
        explicit Layout( World & world )
            : _world( world )
            , _used( static_cast<size_t>( mapWidth * mapHeight ), false )
        {}

        // Returns false if there is not enough place.
        bool build( const Plan & plan );

        const std::vector<Node> & getNodes() const
        {
            return _nodes;
        }

        const std::vector<Passage> & getPassages() const
        {
            return _passages;
        }

    private:
        static size_t _getIndex( const Pos & pos )
        {
            return static_cast<size_t>( pos.y * mapWidth + pos.x );
        }

        // There must be a place for walls near the border.
        static bool _isInside( const Pos & pos )
        {
            return pos.x > 0 && pos.y > 0 && pos.x < mapWidth - 1 && pos.y < mapHeight - 1;
        }

        Node _makeNode( const RoomType type );
        void _place( Node node );
        bool _isPlaceFree( const Node & node ) const;
        // Tiles of rooms and other passages must not be close to this tile, except for the given rooms.
        bool _isRock( const Pos & pos, const Node * first, const Node * second ) const;
        bool _attach( const size_t parent, Node node, const int32_t maxLength, const Gate gate );
        bool _attachToAny( std::vector<size_t> parents, const RoomType type, const int32_t maxLength, const Gate gate );
        std::vector<std::pair<Pos, Pos>> _getDoorPlaces( const Node & node ) const;
        // Returns an empty list if there is no way.
        std::vector<Pos> _findPassage( const Node & first, const Node & second ) const;
        void _connect( const size_t first, const size_t second, std::vector<Pos> tiles, const Gate gate );
        bool _addLoop( const size_t goal, const int32_t maxLength );
        std::vector<int32_t> _getDistances( const size_t from ) const;

        World & _world;
        std::vector<Node> _nodes;
        std::vector<Passage> _passages;
        // Rooms, with all their insides, and passages.
        std::vector<bool> _used;
        std::vector<const RoomTemplate *> _usedTemplates;
    };

    Node Layout::_makeNode( const RoomType type )
    {
        const uint8_t theme = static_cast<uint8_t>( 1U << static_cast<uint8_t>( getTheme( _world.depth ) ) );
        // The hero must not jump over a boss.
        const bool isChasmAllowed = getBossKind( _world.depth ) < 0;

        std::vector<const RoomTemplate *> candidates;

        for ( const bool isRepeatAllowed : { false, true } ) {
            for ( const RoomTemplate & info : getTemplates() ) {
                if ( info.type != type || ( info.themes & theme ) == 0 ) {
                    continue;
                }
                if ( !isRepeatAllowed && std::find( _usedTemplates.begin(), _usedTemplates.end(), &info ) != _usedTemplates.end() ) {
                    continue;
                }
                if ( !isChasmAllowed && std::any_of( info.rows.begin(), info.rows.end(), []( const char * row ) {
                         return std::string( row ).find_first_of( "o=" ) != std::string::npos;
                     } ) ) {
                    continue;
                }

                candidates.push_back( &info );
                if ( info.themes != ANYWHERE ) {
                    // Special rooms of the theme are more interesting.
                    candidates.push_back( &info );
                }
            }

            if ( !candidates.empty() ) {
                break;
            }
        }

        assert( !candidates.empty() );

        const RoomTemplate & info = *Rand::GetWithGen( candidates, _world.generator() );
        _usedTemplates.push_back( &info );

        Node node;
        node.type = type;
        node.taste = info.taste;
        node.shape = makeShape( info, _world );
        return node;
    }

    void Layout::_place( Node node )
    {
        for ( int32_t y = 0; y < node.shape.height; ++y ) {
            for ( int32_t x = 0; x < node.shape.width; ++x ) {
                _used[_getIndex( node.pos + Pos{ x, y } )] = true;
            }
        }

        _nodes.push_back( std::move( node ) );
    }

    bool Layout::_isPlaceFree( const Node & node ) const
    {
        for ( int32_t y = -1; y <= node.shape.height; ++y ) {
            for ( int32_t x = -1; x <= node.shape.width; ++x ) {
                const Pos pos = node.pos + Pos{ x, y };
                const bool isWall = x < 0 || y < 0 || x == node.shape.width || y == node.shape.height;

                if ( ( !isWall && !_isInside( pos ) ) || pos.x < 0 || pos.y < 0 || pos.x >= mapWidth || pos.y >= mapHeight || _used[_getIndex( pos )] ) {
                    return false;
                }
            }
        }

        return true;
    }

    bool Layout::_isRock( const Pos & pos, const Node * first, const Node * second ) const
    {
        if ( !_isInside( pos ) || _used[_getIndex( pos )] ) {
            return false;
        }

        for ( const Pos & direction : directions8 ) {
            const Pos next = pos + direction;
            if ( _used[_getIndex( next )] && !( first != nullptr && first->contains( next ) ) && !( second != nullptr && second->contains( next ) ) ) {
                return false;
            }
        }

        return true;
    }

    std::vector<std::pair<Pos, Pos>> Layout::_getDoorPlaces( const Node & node ) const
    {
        std::vector<std::pair<Pos, Pos>> places;

        for ( int32_t y = 0; y < node.shape.height; ++y ) {
            for ( int32_t x = 0; x < node.shape.width; ++x ) {
                const Pos inside{ x, y };
                if ( !node.shape.isSafe[node.shape.getIndex( inside )] ) {
                    continue;
                }

                for ( const Pos & direction : directions4 ) {
                    if ( !node.shape.isInside( inside + direction ) ) {
                        places.emplace_back( node.pos + inside + direction, direction );
                    }
                }
            }
        }

        return places;
    }

    void Layout::_connect( const size_t first, const size_t second, std::vector<Pos> tiles, const Gate gate )
    {
        assert( !tiles.empty() );

        for ( const Pos & pos : tiles ) {
            _used[_getIndex( pos )] = true;
        }

        _nodes[first].links.push_back( second );
        _nodes[second].links.push_back( first );

        if ( gate == Gate::OPEN ) {
            _nodes[first].doors.push_back( tiles.front() );
        }
        if ( gate == Gate::OPEN || tiles.size() > 1 ) {
            _nodes[second].doors.push_back( tiles.back() );
        }

        _passages.push_back( { std::move( tiles ), gate, false } );
    }

    // The length is the number of tiles of a corridor between two doorways. A negative one means that both rooms have a common wall.
    bool Layout::_attach( const size_t parent, Node node, const int32_t maxLength, const Gate gate )
    {
        const std::vector<std::pair<Pos, Pos>> exits = _getDoorPlaces( _nodes[parent] );
        const std::vector<std::pair<Pos, Pos>> entrances = _getDoorPlaces( node );

        // Prefer places close to other rooms: it makes the floor compact and loops possible.
        Pos center;
        for ( const Node & other : _nodes ) {
            center = center + other.pos + Pos{ other.shape.width / 2, other.shape.height / 2 };
        }
        center.x /= static_cast<int32_t>( _nodes.size() );
        center.y /= static_cast<int32_t>( _nodes.size() );

        int32_t bestScore = std::numeric_limits<int32_t>::max();
        Pos bestPos;
        std::vector<Pos> bestTiles;
        int32_t foundCount = 0;

        for ( int32_t attempt = 0; attempt < 150 && foundCount < 8; ++attempt ) {
            const auto & [exit, direction] = Rand::GetWithGen( exits, _world.generator() );
            const auto & [entrance, entranceDirection] = Rand::GetWithGen( entrances, _world.generator() );
            if ( entranceDirection != direction * -1 ) {
                continue;
            }

            const int32_t length = _world.random( -1, maxLength );

            std::vector<Pos> tiles;
            for ( int32_t i = 0; i < length + 2; ++i ) {
                tiles.push_back( exit + direction * i );
            }

            // Now the room has no position, so its doors are relative.
            node.pos = tiles.back() - entrance;

            if ( !_isPlaceFree( node ) ) {
                continue;
            }

            bool isPossible = true;
            for ( size_t i = 0; i < tiles.size() && isPossible; ++i ) {
                isPossible = !node.contains( tiles[i] ) && _isRock( tiles[i], i == 0 ? &_nodes[parent] : nullptr, nullptr );
            }

            if ( !isPossible ) {
                continue;
            }

            ++foundCount;

            const Pos nodeCenter = node.pos + Pos{ node.shape.width / 2, node.shape.height / 2 };
            const int32_t score = getDistance( nodeCenter, center ) + std::max( length, 0 ) + _world.random( 0, 8 );
            if ( score < bestScore ) {
                bestScore = score;
                bestPos = node.pos;
                bestTiles = std::move( tiles );
            }
        }

        if ( bestTiles.empty() ) {
            return false;
        }

        node.pos = bestPos;
        node.distance = _nodes[parent].distance + 1;
        _place( std::move( node ) );
        _connect( parent, _nodes.size() - 1, std::move( bestTiles ), gate );
        return true;
    }

    bool Layout::_attachToAny( std::vector<size_t> parents, const RoomType type, const int32_t maxLength, const Gate gate )
    {
        for ( const size_t parent : parents ) {
            // Rotate the room or take another one if it does not fit.
            for ( int32_t i = 0; i < 3; ++i ) {
                if ( _attach( parent, _makeNode( type ), maxLength, gate ) ) {
                    return true;
                }

                _usedTemplates.pop_back();
            }
        }

        return false;
    }

    std::vector<int32_t> Layout::_getDistances( const size_t from ) const
    {
        std::vector<int32_t> distances( _nodes.size(), -1 );
        std::vector<size_t> queue{ from };
        distances[from] = 0;

        for ( size_t i = 0; i < queue.size(); ++i ) {
            for ( const size_t next : _nodes[queue[i]].links ) {
                if ( distances[next] < 0 ) {
                    distances[next] = distances[queue[i]] + 1;
                    queue.push_back( next );
                }
            }
        }

        return distances;
    }

    std::vector<Pos> Layout::_findPassage( const Node & first, const Node & second ) const
    {
        const std::vector<std::pair<Pos, Pos>> exits = _getDoorPlaces( first );
        const std::vector<std::pair<Pos, Pos>> entrances = _getDoorPlaces( second );

        // A common wall.
        for ( const auto & [exit, direction] : exits ) {
            for ( const auto & [entrance, entranceDirection] : entrances ) {
                if ( exit == entrance && entranceDirection == direction * -1 && _isRock( exit, &first, &second ) ) {
                    return { exit };
                }
            }
        }

        constexpr int32_t unknown{ -1 };
        std::vector<int32_t> previous( _used.size(), unknown );
        std::vector<Pos> queue;

        for ( const auto & [exit, direction] : exits ) {
            const Pos next = exit + direction;
            if ( _isRock( exit, &first, nullptr ) && _isRock( next, nullptr, nullptr ) && previous[_getIndex( next )] == unknown ) {
                previous[_getIndex( next )] = static_cast<int32_t>( _getIndex( exit ) );
                queue.push_back( next );
            }
        }

        for ( size_t i = 0; i < queue.size(); ++i ) {
            const Pos pos = queue[i];

            for ( const auto & [entrance, direction] : entrances ) {
                if ( entrance + direction == pos && _isRock( entrance, &second, nullptr ) ) {
                    std::vector<Pos> tiles{ entrance };
                    int32_t index = static_cast<int32_t>( _getIndex( pos ) );
                    while ( index != unknown ) {
                        tiles.push_back( { index % mapWidth, index / mapWidth } );
                        index = previous[static_cast<size_t>( index )];
                    }

                    std::reverse( tiles.begin(), tiles.end() );
                    return tiles;
                }
            }

            for ( const Pos & direction : directions4 ) {
                const Pos next = pos + direction;
                if ( _isRock( next, nullptr, nullptr ) && previous[_getIndex( next )] == unknown ) {
                    previous[_getIndex( next )] = static_cast<int32_t>( _getIndex( pos ) );
                    queue.push_back( next );
                }
            }
        }

        return {};
    }

    bool Layout::_addLoop( const size_t goal, const int32_t maxLength )
    {
        int32_t bestScore = std::numeric_limits<int32_t>::max();
        size_t bestFirst = 0;
        size_t bestSecond = 0;
        std::vector<Pos> bestTiles;

        const std::vector<int32_t> fromStart = _getDistances( 0 );
        const std::vector<int32_t> fromGoal = _getDistances( goal );

        for ( size_t first = 0; first < _nodes.size(); ++first ) {
            const std::vector<int32_t> distances = _getDistances( first );

            for ( size_t second = first + 1; second < _nodes.size(); ++second ) {
                const auto isSuitable = [this]( const Node & node ) {
                    return ( node.type == RoomType::START && _world.depth > 1 ) || node.type == RoomType::NORMAL || node.type == RoomType::ARENA;
                };

                if ( distances[second] < 2 || !isSuitable( _nodes[first] ) || !isSuitable( _nodes[second] ) ) {
                    continue;
                }

                // The way to the end of the floor must not become too short.
                if ( std::min( fromStart[first] + fromGoal[second], fromStart[second] + fromGoal[first] ) + 1 < 3 ) {
                    continue;
                }

                std::vector<Pos> tiles = _findPassage( _nodes[first], _nodes[second] );
                const int32_t length = static_cast<int32_t>( tiles.size() );
                if ( length == 0 || length > maxLength ) {
                    continue;
                }

                const int32_t score = length - 3 * std::min( distances[second], 4 ) + _world.random( 0, 2 );
                if ( score < bestScore ) {
                    bestScore = score;
                    bestFirst = first;
                    bestSecond = second;
                    bestTiles = std::move( tiles );
                }
            }
        }

        if ( bestTiles.empty() ) {
            return false;
        }

        _connect( bestFirst, bestSecond, std::move( bestTiles ), Gate::OPEN );
        return true;
    }

    bool Layout::build( const Plan & plan )
    {
        // Start near a border to have enough place for a long way.
        Node start = _makeNode( RoomType::START );
        start.pos.x = _world.random( 2, mapWidth - start.shape.width - 2 );
        start.pos.y = _world.random( 2, mapHeight - start.shape.height - 2 );
        if ( _world.chance( 50 ) ) {
            start.pos.x = _world.chance( 50 ) ? _world.random( 2, 6 ) : mapWidth - start.shape.width - _world.random( 2, 6 );
        }
        else {
            start.pos.y = _world.chance( 50 ) ? _world.random( 2, 5 ) : mapHeight - start.shape.height - _world.random( 2, 5 );
        }
        _place( std::move( start ) );

        for ( size_t i = 0; i < plan.chainLength; ++i ) {
            if ( !_attachToAny( { i }, plan.hubs[i], 2, Gate::OPEN ) ) {
                return false;
            }
        }

        size_t goal = _nodes.size();
        if ( !_attachToAny( { goal - 1 }, plan.hasBoss ? RoomType::BOSS : RoomType::STAIRS, 2, Gate::OPEN ) ) {
            return false;
        }

        if ( plan.hasBoss ) {
            Node node;
            node.type = RoomType::STAIRS;
            node.shape = makeShape( getExitTemplate(), _world );
            if ( !_attach( goal, std::move( node ), 0, Gate::OPEN ) ) {
                return false;
            }
        }

        const auto getHubs = [this]( const bool isStartIncluded, const bool isArenaIncluded ) {
            std::vector<size_t> hubs;
            for ( size_t i = 0; i < _nodes.size(); ++i ) {
                const RoomType type = _nodes[i].type;
                if ( type == RoomType::NORMAL || ( type == RoomType::START && isStartIncluded ) || ( type == RoomType::ARENA && isArenaIncluded ) ) {
                    hubs.push_back( i );
                }
            }

            Rand::ShuffleWithGen( hubs, _world.generator() );
            // Do not put everything around one room.
            std::stable_sort( hubs.begin(), hubs.end(), [this]( const size_t left, const size_t right ) {
                return std::max<size_t>( _nodes[left].links.size(), 2 ) < std::max<size_t>( _nodes[right].links.size(), 2 );
            } );
            return hubs;
        };

        for ( size_t i = plan.chainLength; i < plan.hubs.size(); ++i ) {
            // The second way from the start is a good choice for the player.
            std::vector<size_t> parents = getHubs( _world.depth > 1 || plan.hubs[i] != RoomType::ARENA, true );
            if ( !_attachToAny( std::move( parents ), plan.hubs[i], 2, Gate::OPEN ) ) {
                return false;
            }
        }

        if ( !_addLoop( goal, 7 ) ) {
            return false;
        }
        if ( _addLoop( goal, 5 ) ) {
            _passages.back().isShortcut = true;
        }

        for ( const RoomType type : plan.leaves ) {
            const bool isGated = type == RoomType::VAULT || type == RoomType::SECRET;
            const Gate gate = isGated ? ( type == RoomType::VAULT ? Gate::LOCKED : Gate::CRACKED ) : Gate::OPEN;
            if ( !_attachToAny( getHubs( type != RoomType::TREASURE, !isGated ), type, isGated ? -1 : 2, gate ) ) {
                return false;
            }
        }

        const std::vector<int32_t> distances = _getDistances( 0 );
        for ( size_t i = 0; i < _nodes.size(); ++i ) {
            _nodes[i].distance = distances[i];
        }

        return true;
    }

    // ---------------------------------------------------------------- Creatures

    bool isGoodForEnemy( const Floor & floor, const Pos & pos )
    {
        const Cell & cell = floor.at( pos );
        return cell.type == TileType::FLOOR && cell.fire == 0;
    }

    bool isOccupied( const World & world, const Pos & pos )
    {
        if ( world.hero.pos == pos || world.floor.stairs == pos ) {
            return true;
        }

        return std::any_of( world.enemies.begin(), world.enemies.end(), [&pos]( const Actor & enemy ) { return enemy.isAlive() && enemy.pos == pos; } )
               || std::any_of( world.floor.pickups.begin(), world.floor.pickups.end(), [&pos]( const Pickup & pickup ) { return pickup.pos == pos; } );
    }

    int32_t getDistanceToDoors( const Room & room, const Pos & pos )
    {
        int32_t distance = std::numeric_limits<int32_t>::max();
        for ( const Pos & door : room.doors ) {
            distance = std::min( distance, getDistance( door, pos ) );
        }
        return distance;
    }

    // Returns tiles of the room which can be reached from its doors without any danger. It works for closed doors as well.
    std::vector<Pos> getSafeTiles( const World & world, const Room & room )
    {
        std::vector<Pos> tiles;

        const auto addNeighbours = [&world, &room, &tiles]( const Pos & pos ) {
            for ( const Pos & direction : directions4 ) {
                const Pos next = pos + direction;
                if ( room.contains( next ) && isGoodForEnemy( world.floor, next ) && std::find( tiles.begin(), tiles.end(), next ) == tiles.end() ) {
                    tiles.push_back( next );
                }
            }
        };

        for ( const Pos & door : room.doors ) {
            addNeighbours( door );
        }

        for ( size_t i = 0; i < tiles.size(); ++i ) {
            const Pos pos = tiles[i];
            addNeighbours( pos );
        }

        return tiles;
    }

    // Enemies are placed on the preferred tiles first.
    void placeGroup( World & world, const Room & room, const std::vector<int32_t> & group, const std::vector<Pos> & preferred, const bool isAwake )
    {
        const std::vector<Pos> tiles = getSafeTiles( world, room );
        std::vector<Pos> places;
        std::vector<Pos> others;

        for ( const bool isPreferred : { true, false } ) {
            // It is better to be close to a door than to the hero.
            for ( const auto & [heroDistance, doorDistance] : { std::make_pair( 4, 3 ), std::make_pair( 4, 1 ), std::make_pair( 2, 1 ) } ) {
                others.clear();

                for ( const Pos & pos : tiles ) {
                    if ( isPreferred && std::find( preferred.begin(), preferred.end(), pos ) == preferred.end() ) {
                        continue;
                    }

                    if ( std::find( places.begin(), places.end(), pos ) == places.end() && !isOccupied( world, pos ) && getDistance( world.hero.pos, pos ) >= heroDistance
                         && getDistanceToDoors( room, pos ) >= doorDistance ) {
                        others.push_back( pos );
                    }
                }

                Rand::ShuffleWithGen( others, world.generator() );
                places.insert( places.end(), others.begin(), others.end() );

                if ( isPreferred ) {
                    // Do not use preferred places if they are too close to something.
                    break;
                }
            }
        }

        for ( size_t i = 0; i < group.size() && i < places.size(); ++i ) {
            Actor enemy = makeEnemy( group[i], world.depth );
            enemy.pos = places[i];
            enemy.isAwake = isAwake;
            enemy.facing = directions4[static_cast<size_t>( world.random( 0, 1 ) ) * 2 + 1];
            world.enemies.push_back( std::move( enemy ) );
        }
    }

    // ---------------------------------------------------------------- Filling of the floor

    class Filler
    {
    public:
        Filler( World & world, const Layout & layout )
            : _world( world )
            , _floor( world.floor )
            , _nodes( layout.getNodes() )
        {
            _makeTiles( layout );
        }

        void fill()
        {
            _placeEnemies();
            _placeGoods();
            _fillSpecialRooms();
            _placeLoot();
            _placeTorches();
        }

    private:
        // Returns positions of all tiles of the room which look like this in its template.
        std::vector<Pos> _getTiles( const size_t roomId, const char tile ) const
        {
            const Node & node = _nodes[roomId];

            std::vector<Pos> tiles;
            for ( int32_t y = 0; y < node.shape.height; ++y ) {
                for ( int32_t x = 0; x < node.shape.width; ++x ) {
                    if ( node.shape.at( { x, y } ) == tile ) {
                        tiles.push_back( node.pos + Pos{ x, y } );
                    }
                }
            }

            return tiles;
        }

        void _addFixture( const FixtureType type, const Pos & pos )
        {
            Fixture fixture;
            fixture.type = type;
            fixture.pos = pos;
            _floor.fixtures.push_back( fixture );
            _floor.at( pos ).type = TileType::OBJECT;
        }

        void _addPickup( const PickupType type, const Pos & pos, const int32_t value )
        {
            Pickup pickup;
            pickup.type = type;
            pickup.pos = pos;
            pickup.value = value;
            _floor.pickups.push_back( pickup );
        }

        void _addArtifact( const Pos & pos, const Rarity rarity, const int32_t group, const bool isForSale, const int32_t healthPrice )
        {
            Pickup pickup;
            pickup.type = PickupType::ARTIFACT;
            pickup.pos = pos;
            pickup.itemId = getRandomItem( _world, rarity );
            if ( pickup.itemId <= 0 ) {
                // The hero has everything.
                _addPickup( PickupType::CHEST, pos, 0 );
                return;
            }

            pickup.group = group;
            pickup.healthPrice = healthPrice;
            if ( isForSale ) {
                // The hero gets more and more gold.
                pickup.goldPrice = getItemPrice( pickup.itemId ) * _world.depth * 7 / 2;
            }

            _floor.pickups.push_back( pickup );
        }

        void _makeTiles( const Layout & layout );
        void _pourWater();
        void _placeEnemies();
        void _placeGoods();
        void _fillSpecialRooms();
        void _placeLoot();
        void _placeTorches();
        int32_t _getBudget( const Node & node );

        World & _world;
        Floor & _floor;
        const std::vector<Node> & _nodes;
    };

    void Filler::_makeTiles( const Layout & layout )
    {
        _floor = {};
        _floor.width = mapWidth;
        _floor.height = mapHeight;
        _floor.theme = getTheme( _world.depth );
        _floor.enemyTheme = _floor.theme;
        if ( _world.depth == _world.eventDepth ) {
            _floor.event = static_cast<FloorEvent>( _world.random( 1, static_cast<int32_t>( FloorEvent::COUNT ) - 1 ) );
        }
        if ( _floor.event == FloorEvent::FLOOD ) {
            _floor.eventTurns = 15;
        }
        else if ( _floor.event == FloorEvent::GOLD_RUSH ) {
            _floor.eventTurns = 160;
        }
        _floor.cells.resize( static_cast<size_t>( mapWidth * mapHeight ) );
        _floor.stairs = { -1, -1 };

        for ( size_t roomId = 0; roomId < _nodes.size(); ++roomId ) {
            const Node & node = _nodes[roomId];

            Room room;
            room.type = node.type;
            room.x = node.pos.x;
            room.y = node.pos.y;
            room.width = node.shape.width;
            room.height = node.shape.height;
            room.doors = node.doors;
            room.isCleared = true;
            _floor.rooms.push_back( std::move( room ) );

            for ( int32_t y = 0; y < node.shape.height; ++y ) {
                for ( int32_t x = 0; x < node.shape.width; ++x ) {
                    const Pos pos = node.pos + Pos{ x, y };
                    Cell & cell = _floor.at( pos );
                    cell.room = static_cast<int16_t>( roomId );
                    cell.type = TileType::FLOOR;

                    switch ( node.shape.at( { x, y } ) ) {
                    case ' ':
                        cell.type = TileType::NOTHING;
                        cell.room = -1;
                        break;
                    case '#':
                        cell.type = TileType::WALL;
                        cell.room = -1;
                        break;
                    case '~':
                        cell.type = TileType::WATER;
                        break;
                    case 'o':
                        cell.type = TileType::CHASM;
                        break;
                    case '^':
                        cell.type = TileType::SPIKES;
                        break;
                    case '1':
                        cell.type = TileType::SPIKES;
                        cell.variant = 1;
                        break;
                    case '2':
                        cell.type = TileType::SPIKES;
                        cell.variant = 2;
                        break;
                    case 'f':
                        cell.fire = eternalFire;
                        break;
                    case '%':
                        cell.type = TileType::CRACKED_WALL;
                        break;
                    case '=':
                        cell.type = TileType::CRUMBLING;
                        break;
                    case '*':
                        if ( node.type == RoomType::CRUMBLING ) {
                            cell.type = TileType::CRUMBLING;
                        }
                        break;
                    case 'I':
                        _addFixture( FixtureType::IDOL, pos );
                        break;
                    case 'C':
                        _addFixture( FixtureType::CAGE, pos );
                        break;
                    case 'S':
                        _addFixture( FixtureType::STATUE, pos );
                        break;
                    case 'R':
                        _addFixture( FixtureType::SCROLL, pos );
                        break;
                    case 'F':
                        _addFixture( FixtureType::FORGE, pos );
                        break;
                    case 'K':
                        _addFixture( FixtureType::POWDER_KEG, pos );
                        break;
                    case 'H':
                        _floor.start = pos;
                        break;
                    case '>':
                        cell.type = TileType::STAIRS;
                        _floor.stairs = pos;
                        break;
                    default:
                        break;
                    }
                }
            }
        }

        for ( const Passage & passage : layout.getPassages() ) {
            for ( size_t i = 0; i < passage.tiles.size(); ++i ) {
                Cell & cell = _floor.at( passage.tiles[i] );
                cell.type = ( i == 0 || i + 1 == passage.tiles.size() ) ? TileType::DOORWAY : TileType::FLOOR;
            }

            if ( passage.isShortcut && passage.tiles.size() > 3 && _world.chance( 60 ) ) {
                // Blades go up and down one after another: run through them in the right rhythm.
                for ( size_t i = 1; i + 1 < passage.tiles.size(); ++i ) {
                    Cell & cell = _floor.at( passage.tiles[i] );
                    cell.type = TileType::SPIKES;
                    cell.variant = static_cast<uint8_t>( i % 2 + 1 );
                }
            }

            if ( passage.gate == Gate::LOCKED ) {
                _floor.at( passage.tiles.front() ).type = TileType::LOCKED_DOOR;
            }
            else if ( passage.gate == Gate::CRACKED ) {
                _floor.at( passage.tiles.front() ).type = TileType::CRACKED_WALL;
            }
        }

        for ( int32_t y = 0; y < _floor.height; ++y ) {
            for ( int32_t x = 0; x < _floor.width; ++x ) {
                const Pos pos{ x, y };
                Cell & cell = _floor.at( pos );

                if ( cell.type == TileType::NOTHING || cell.type == TileType::WALL ) {
                    // Rock inside of big pillars is not visible.
                    const bool isNearFloor = std::any_of( directions8.begin(), directions8.end(), [this, &pos]( const Pos & direction ) {
                        const Pos next = pos + direction;
                        return _floor.isInside( next ) && _floor.at( next ).type != TileType::NOTHING && _floor.at( next ).type != TileType::WALL;
                    } );
                    cell.type = isNearFloor ? TileType::WALL : TileType::NOTHING;
                }

                if ( cell.type != TileType::SPIKES && cell.type != TileType::CRUMBLING ) {
                    cell.variant = static_cast<uint8_t>( _world.random( 0, 255 ) );
                }
            }
        }

        if ( _floor.event == FloorEvent::FLOOD ) {
            _pourWater();
        }

        _world.hero.pos = _floor.start;
    }

    void Filler::_pourWater()
    {
        // Lakes grow tile by tile and never divide the floor.
        for ( const Node & node : _nodes ) {
            if ( node.type != RoomType::NORMAL && node.type != RoomType::ARENA ) {
                continue;
            }

            const auto isGood = [this, &node]( const Pos & pos ) {
                const Pos inside = pos - node.pos;
                if ( !node.shape.isInside( inside ) || node.shape.at( inside ) != '.' || _floor.at( pos ).type != TileType::FLOOR || _floor.at( pos ).fire > 0
                     || getDistance( pos, _floor.start ) < 3 ) {
                    return false;
                }
                // Doors must stay free.
                const bool isNearPassage = std::any_of( directions8.begin(), directions8.end(), [this, &pos]( const Pos & direction ) {
                    const Cell & cell = _floor.at( pos + direction );
                    return cell.room < 0 && cell.type != TileType::WALL && cell.type != TileType::NOTHING;
                } );
                return !isNearPassage && !isCrossing( _floor, pos );
            };

            for ( int32_t i = node.shape.width * node.shape.height / 26 + 1; i > 0; --i ) {
                std::vector<Pos> shore{ node.pos + Pos{ _world.random( 0, node.shape.width - 1 ), _world.random( 0, node.shape.height - 1 ) } };
                int32_t size = _world.random( 4, 10 );
                while ( size > 0 && !shore.empty() ) {
                    const size_t index = static_cast<size_t>( _world.random( 0, static_cast<int32_t>( shore.size() ) - 1 ) );
                    const Pos pos = shore[index];
                    shore.erase( shore.begin() + static_cast<ptrdiff_t>( index ) );
                    if ( !isGood( pos ) ) {
                        continue;
                    }

                    _floor.at( pos ).type = TileType::WATER;
                    --size;
                    for ( const Pos & direction : directions4 ) {
                        shore.push_back( pos + direction );
                    }
                }
            }
        }
    }

    int32_t Filler::_getBudget( const Node & node )
    {
        const int32_t depth = _world.depth;

        if ( node.type == RoomType::ARENA ) {
            return 2 + depth * 2;
        }

        if ( node.type == RoomType::STAIRS ) {
            return depth;
        }

        if ( depth == 1 && node.distance <= 1 ) {
            // The first fight.
            return 2;
        }

        // Rooms far from the start are more dangerous.
        const int32_t area = node.shape.width * node.shape.height;
        const int32_t budget = depth * 5 / 2 + node.distance / 2 + ( _world.chance( 25 ) ? 1 : 0 );
        return area < 40 ? std::max( budget * 2 / 3, 2 ) : budget;
    }

    void Filler::_placeEnemies()
    {
        for ( size_t roomId = 0; roomId < _nodes.size(); ++roomId ) {
            const Node & node = _nodes[roomId];
            Room & room = _floor.rooms[roomId];

            if ( node.type == RoomType::BOSS ) {
                const std::vector<Pos> places = _getTiles( roomId, 'B' );
                assert( places.size() == 1 );

                Actor boss = makeEnemy( getRandomBossKind( _world ), _world.depth );
                boss.pos = places.front();
                boss.isAwake = false;
                _world.enemies.push_back( std::move( boss ) );
                room.isCleared = false;
                continue;
            }

            const bool isGuarded = node.type == RoomType::STAIRS && _world.depth > 1 && getBossKind( _world.depth ) < 0;
            if ( node.type != RoomType::NORMAL && node.type != RoomType::ARENA && node.type != RoomType::PRISON && !isGuarded ) {
                continue;
            }

            const int32_t budget = _getBudget( node );

            if ( _floor.event == FloorEvent::INVASION ) {
                // Every second room belongs to strangers.
                const Theme stranger = _floor.theme == Theme::WARRENS ? ( _world.chance( 50 ) ? Theme::CRYPT : Theme::FURNACE ) : Theme::WARRENS;
                _floor.enemyTheme = _world.chance( 60 ) ? stranger : _floor.theme;
            }

            // Choose the group which suits this room better than others.
            std::vector<int32_t> group = getRandomGroup( _world, budget );
            for ( int32_t i = 0; i < 3 && node.taste != Taste::ANY; ++i ) {
                std::vector<int32_t> other = getRandomGroup( _world, budget );
                if ( !other.empty() && ( group.empty() || getGroupScore( other, node.taste ) > getGroupScore( group, node.taste ) ) ) {
                    group = std::move( other );
                }
            }

            placeGroup( _world, room, group, _getTiles( roomId, 'e' ), false );

            if ( node.type == RoomType::ARENA ) {
                room.wavesLeft = _world.depth == 1 ? 1 : _world.random( 1, 2 );
            }
            room.isCleared = room.wavesLeft == 0 && group.empty();
        }
    }

    void Filler::_placeGoods()
    {
        int32_t group = 0;

        for ( size_t roomId = 0; roomId < _nodes.size(); ++roomId ) {
            const RoomType type = _nodes[roomId].type;

            std::vector<Pos> pedestals = _getTiles( roomId, 'a' );
            Rand::ShuffleWithGen( pedestals, _world.generator() );
            ++group;

            switch ( type ) {
            case RoomType::START:
                if ( _world.depth == 1 ) {
                    for ( const Pos & pos : pedestals ) {
                        _addArtifact( pos, Rarity::COMMON, group, false, 0 );
                    }
                }
                break;
            case RoomType::TREASURE:
                for ( const Pos & pos : pedestals ) {
                    _addArtifact( pos, Rarity::COMMON, group, false, 0 );
                }
                break;
            case RoomType::VAULT:
                for ( const Pos & pos : pedestals ) {
                    _addArtifact( pos, Rarity::RARE, group, false, 0 );
                }
                break;
            case RoomType::ALTAR:
                // A small sacrifice or a big one.
                assert( pedestals.size() == 2 );
                _addArtifact( pedestals[0], Rarity::RARE, group, false, 2 );
                _addArtifact( pedestals[1], Rarity::LEGENDARY, group, false, 3 );
                break;
            case RoomType::SHOP: {
                // The hero can buy as much as he likes but he never has enough gold for everything.
                for ( const Pos & pos : pedestals ) {
                    _addArtifact( pos, Rarity::COMMON, 0, true, 0 );
                }

                const std::vector<Pos> goods = _getTiles( roomId, 'c' );
                assert( goods.size() == 3 );
                _addPickup( PickupType::CONSUMABLE, goods[0], static_cast<int32_t>( Consumable::MERCURY ) );
                _floor.pickups.back().goldPrice = 10 + _world.depth * 5;
                _addPickup( PickupType::CONSUMABLE, goods[1], static_cast<int32_t>( _world.chance( 50 ) ? Consumable::SULFUR : Consumable::CRYSTAL ) );
                _floor.pickups.back().goldPrice = 8 + _world.depth * 4;
                _addPickup( PickupType::OIL, goods[2], 60 );
                _floor.pickups.back().goldPrice = 6 + _world.depth * 3;
                break;
            }
            default:
                break;
            }
        }
    }

    void Filler::_fillSpecialRooms()
    {
        // The biggest and the most interesting creatures of this theme: they are prisoners and champions.
        std::vector<int32_t> kinds;
        for ( const EnemyInfo & info : getEnemies() ) {
            if ( info.theme == _floor.theme && info.cost >= 3 && !info.isGhost ) {
                kinds.push_back( info.kind );
            }
        }
        Rand::ShuffleWithGen( kinds, _world.generator() );

        for ( size_t roomId = 0; roomId < _nodes.size(); ++roomId ) {
            const RoomType type = _nodes[roomId].type;
            const std::vector<Pos> places = _getTiles( roomId, '*' );
            const int32_t group = 500 + static_cast<int32_t>( roomId );

            switch ( type ) {
            case RoomType::CURSE:
                _addPickup( PickupType::CHEST, places.front(), 2 );
                break;
            case RoomType::PRISON:
                _addPickup( PickupType::KEY, places.front(), 1 );
                break;
            case RoomType::BLADES:
            case RoomType::COLLAPSE:
            case RoomType::FLAMES:
            case RoomType::SIEGE:
                for ( const Pos & pos : _getTiles( roomId, 'a' ) ) {
                    _addArtifact( pos, Rarity::COMMON, group, false, 0 );
                }
                break;
            case RoomType::DUEL:
                for ( const Pos & pos : _getTiles( roomId, 'a' ) ) {
                    _addArtifact( pos, Rarity::RARE, group, false, 0 );
                }
                break;
            case RoomType::CRUMBLING:
                for ( const Pos & pos : _getTiles( roomId, 'a' ) ) {
                    _addArtifact( pos, Rarity::COMMON, group, false, 0 );
                }
                for ( const Pos & pos : places ) {
                    _addPickup( PickupType::GOLD, pos, _world.random( 6, 9 ) + _world.depth * 2 );
                }
                break;
            default:
                break;
            }
        }

        int32_t scroll = 0;
        for ( Fixture & fixture : _floor.fixtures ) {
            if ( fixture.type == FixtureType::CAGE || fixture.type == FixtureType::STATUE ) {
                // All of them are different. A champion must be strong.
                const auto iter = std::find_if( kinds.begin(), kinds.end(),
                                                [&fixture]( const int32_t kind ) { return fixture.type != FixtureType::STATUE || getEnemy( kind ).cost >= 4; } );
                assert( iter != kinds.end() );
                fixture.value = *iter;
                kinds.erase( iter );
            }
            else if ( fixture.type == FixtureType::SCROLL ) {
                fixture.value = scroll % static_cast<int32_t>( Scroll::COUNT );
                ++scroll;
            }
        }
    }

    void Filler::_placeLoot()
    {
        const int32_t depth = _world.depth;

        const auto getGold = [this, depth]() { return _world.random( 3, 6 ) + depth; };
        const auto getConsumable = [this]() { return _world.random( 0, static_cast<int32_t>( Consumable::COUNT ) - 1 ); };

        // Good places and then all others.
        std::vector<std::vector<Pos>> goodPlaces;
        std::vector<std::vector<Pos>> otherPlaces;
        size_t vaultId = _nodes.size();
        bool hasSecret = false;

        for ( size_t roomId = 0; roomId < _nodes.size(); ++roomId ) {
            const Node & node = _nodes[roomId];
            const std::vector<Pos> places = _getTiles( roomId, '*' );

            if ( node.type == RoomType::VAULT ) {
                vaultId = roomId;
                for ( const Pos & pos : places ) {
                    _addPickup( PickupType::GOLD, pos, getGold() * 2 );
                }
            }
            else if ( node.type == RoomType::SECRET ) {
                hasSecret = true;
                assert( places.size() >= 2 );
                // It is worth a bomb: a choice of two good artifacts.
                for ( size_t i = 0; i < 2; ++i ) {
                    _addArtifact( places[i], Rarity::RARE, 700, false, 0 );
                }
                for ( size_t i = 2; i < places.size(); ++i ) {
                    _addPickup( PickupType::CONSUMABLE, places[i], getConsumable() );
                }
            }
            else if ( node.type == RoomType::STAIRS && !places.empty() ) {
                // Get well after the boss.
                assert( places.size() == 2 );
                _addPickup( PickupType::HEART, places[0], 5 );
                _addPickup( PickupType::OIL, places[1], 50 );
            }

            goodPlaces.emplace_back();
            otherPlaces.emplace_back();
            if ( node.type != RoomType::NORMAL ) {
                continue;
            }

            for ( const Pos & pos : _getTiles( roomId, '$' ) ) {
                if ( _world.chance( 35 ) ) {
                    _addPickup( PickupType::CHEST, pos, 0 );
                }
                else if ( _world.chance( 50 ) ) {
                    _addPickup( PickupType::CONSUMABLE, pos, getConsumable() );
                }
                else {
                    _addPickup( PickupType::GOLD, pos, getGold() * 2 );
                }
            }

            for ( const Pos & pos : places ) {
                if ( !isOccupied( _world, pos ) ) {
                    goodPlaces.back().push_back( pos );
                }
            }
            Rand::ShuffleWithGen( goodPlaces.back(), _world.generator() );

            const Room & room = _floor.rooms[roomId];
            for ( int32_t y = 0; y < node.shape.height; ++y ) {
                for ( int32_t x = 0; x < node.shape.width; ++x ) {
                    const Pos pos = node.pos + Pos{ x, y };
                    if ( node.shape.isSafe[node.shape.getIndex( { x, y } )] && node.shape.at( { x, y } ) == '.' && _floor.at( pos ).type == TileType::FLOOR
                         && !isOccupied( _world, pos ) && getDistanceToDoors( room, pos ) > 3 ) {
                        otherPlaces.back().push_back( pos );
                    }
                }
            }
            Rand::ShuffleWithGen( otherPlaces.back(), _world.generator() );
        }

        const auto takePlace = [&goodPlaces, &otherPlaces]( const size_t roomId ) {
            std::vector<Pos> & places = goodPlaces[roomId].empty() ? otherPlaces[roomId] : goodPlaces[roomId];
            if ( places.empty() ) {
                return Pos{ -1, -1 };
            }

            const Pos pos = places.back();
            places.pop_back();
            return pos;
        };

        std::vector<size_t> rooms;
        for ( size_t roomId = 0; roomId < _nodes.size(); ++roomId ) {
            if ( _nodes[roomId].type == RoomType::NORMAL ) {
                rooms.push_back( roomId );
            }
        }
        Rand::ShuffleWithGen( rooms, _world.generator() );

        if ( vaultId < _nodes.size() ) {
            // The key is as far as possible from the vault.
            std::vector<size_t> candidates = rooms;
            const Pos vault = _nodes[vaultId].pos;
            std::stable_sort( candidates.begin(), candidates.end(), [this, &vault]( const size_t left, const size_t right ) {
                return getDistance( _nodes[left].pos, vault ) > getDistance( _nodes[right].pos, vault );
            } );

            for ( const size_t roomId : candidates ) {
                const Pos pos = takePlace( roomId );
                if ( pos.x >= 0 ) {
                    _addPickup( PickupType::KEY, pos, 1 );
                    break;
                }
            }
        }

        std::vector<std::pair<PickupType, int32_t>> loot;
        loot.emplace_back( PickupType::CHEST, 0 );
        // Something to break the wall with.
        loot.emplace_back( PickupType::CONSUMABLE, hasSecret ? static_cast<int32_t>( Consumable::SULFUR ) : getConsumable() );
        loot.emplace_back( PickupType::HEART, 3 );
        loot.emplace_back( PickupType::OIL, 40 );

        if ( _floor.event == FloorEvent::DARKNESS ) {
            loot.front().second = 1;
        }
        if ( _floor.event == FloorEvent::DARKNESS ) {
            loot.emplace_back( PickupType::CHEST, 0 );
            loot.emplace_back( PickupType::CHEST, 0 );
            loot.emplace_back( PickupType::HEART, 3 );
        }

        std::vector<std::pair<PickupType, int32_t>> small;
        small.emplace_back( PickupType::CONSUMABLE, getConsumable() );
        if ( depth > 1 || _world.chance( 50 ) ) {
            small.emplace_back( PickupType::HEART, 3 );
        }
        if ( depth > 2 || _world.chance( 50 ) ) {
            small.emplace_back( PickupType::OIL, 30 );
        }
        for ( int32_t i = _world.random( 3, 4 ); i > 0; --i ) {
            small.emplace_back( PickupType::GOLD, getGold() );
        }

        Rand::ShuffleWithGen( loot, _world.generator() );
        Rand::ShuffleWithGen( small, _world.generator() );
        loot.insert( loot.end(), small.begin(), small.end() );

        const size_t meltingStart = loot.size();
        if ( _floor.event == FloorEvent::GOLD_RUSH ) {
            for ( int32_t i = 0; i < 26; ++i ) {
                loot.emplace_back( PickupType::GOLD, _world.random( 4, 7 ) + depth );
            }
        }

        size_t next = 0;
        for ( size_t lootId = 0; lootId < loot.size(); ++lootId ) {
            for ( size_t i = 0; i < rooms.size(); ++i ) {
                const Pos pos = takePlace( rooms[next] );
                next = ( next + 1 ) % rooms.size();
                if ( pos.x >= 0 ) {
                    _addPickup( loot[lootId].first, pos, loot[lootId].second );
                    _floor.pickups.back().isMelting = lootId >= meltingStart;
                    break;
                }
            }
        }
    }

    void Filler::_placeTorches()
    {
        for ( size_t roomId = 0; roomId < _nodes.size(); ++roomId ) {
            const Node & node = _nodes[roomId];

            std::vector<Pos> places;
            for ( int32_t y = -1; y < node.shape.height - 1; ++y ) {
                for ( int32_t x = 0; x < node.shape.width; ++x ) {
                    const Pos below = node.pos + Pos{ x, y + 1 };
                    const Pos pos = node.pos + Pos{ x, y };
                    const Cell & floorCell = _floor.at( below );
                    const bool isPedestal
                        = std::any_of( _floor.pickups.begin(), _floor.pickups.end(), [&below]( const Pickup & pickup ) { return pickup.pos == below; } );

                    if ( _floor.at( pos ).type == TileType::WALL && floorCell.type == TileType::FLOOR && floorCell.fire == 0 && !isPedestal && node.shape.isSafe[node.shape.getIndex( { x, y + 1 } )] ) {
                        places.push_back( pos );
                    }
                }
            }

            Rand::ShuffleWithGen( places, _world.generator() );

            int32_t count = _world.random( 1, 3 );
            if ( node.type == RoomType::BOSS || node.type == RoomType::ARENA ) {
                count = 3;
            }
            else if ( node.type != RoomType::NORMAL ) {
                count = std::min( count, 2 );
            }

            std::vector<Pos> chosen;
            for ( const Pos & pos : places ) {
                if ( static_cast<int32_t>( chosen.size() ) >= count ) {
                    break;
                }
                if ( std::any_of( chosen.begin(), chosen.end(), [&pos]( const Pos & other ) { return getRange( pos, other ) < 3; } ) ) {
                    continue;
                }

                chosen.push_back( pos );

                // Every floor is darker than the previous one. The fire of the first and the most important rooms always burns.
                const bool isAlwaysBurning = node.type == RoomType::START || node.type == RoomType::ARENA || node.type == RoomType::BOSS;
                const bool isBurntOut = !isAlwaysBurning && _world.chance( _floor.event == FloorEvent::DARKNESS ? 85 : 15 + _world.depth * 9 );
                _floor.at( pos ).torch = isBurntOut ? WallTorch::BURNT_OUT : WallTorch::BURNING;
            }
        }
    }
}

namespace Dungeon
{
    Theme getTheme( const int32_t depth )
    {
        if ( depth <= 2 ) {
            return Theme::CRYPT;
        }

        return depth <= 4 ? Theme::WARRENS : Theme::FURNACE;
    }

    bool isCrossing( const Floor & floor, const Pos & pos )
    {
        const auto isWalkable = [&floor]( const Pos & place ) {
            if ( !floor.isInside( place ) ) {
                return false;
            }
            const Cell & cell = floor.at( place );
            switch ( cell.type ) {
            case TileType::NOTHING:
            case TileType::WALL:
            case TileType::OBJECT:
            case TileType::CHASM:
            case TileType::WATER:
                return false;
            case TileType::SPIKES:
                return cell.variant != 0;
            default:
                return cell.fire == 0;
            }
        };

        // Neighbours in a circle. Those who can be reached from each other without the middle tile belong to the same part.
        constexpr std::array<Pos, 8> circle{ Pos{ 0, -1 }, Pos{ 1, -1 }, Pos{ 1, 0 }, Pos{ 1, 1 }, Pos{ 0, 1 }, Pos{ -1, 1 }, Pos{ -1, 0 }, Pos{ -1, -1 } };
        std::array<bool, 8> isOpen{};
        for ( size_t i = 0; i < circle.size(); ++i ) {
            isOpen[i] = isWalkable( pos + circle[i] );
        }

        int32_t parts = 0;
        for ( size_t i = 0; i < circle.size(); i += 2 ) {
            // The part is counted at its last neighbour.
            const size_t corner = i + 1;
            const size_t next = ( i + 2 ) % circle.size();
            if ( isOpen[i] && !( isOpen[corner] && isOpen[next] ) ) {
                ++parts;
            }
        }
        return parts > 1;
    }

    void generateFloor( World & world )
    {
        while ( true ) {
            Layout layout( world );
            if ( layout.build( makePlan( world ) ) ) {
                Filler( world, layout ).fill();

                for ( const Room & room : world.floor.rooms ) {
                    world.usedRooms |= 1U << static_cast<uint32_t>( room.type );
                }
                return;
            }
        }
    }

    void spawnGroup( World & world, const Room & room, const int32_t budget )
    {
        placeGroup( world, room, getRandomGroup( world, budget ), {}, true );
    }
}
