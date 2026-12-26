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

#include "dungeon_records.h"

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

#include "dungeon_heroes.h"
#include "dungeon_save.h"
#include "system.h"
#include "tinyconfig.h"
#include "tools.h"

namespace
{
    using namespace Dungeon;

    std::string getRecordsFilePath()
    {
        return getUserFilePath( "fheroes2_dungeon.records" );
    }

    // Numbers are separated by commas. Everything that is not a number becomes zero.
    std::vector<int32_t> parseNumbers( const std::string & text )
    {
        std::vector<int32_t> result;

        for ( const std::string & part : StringSplit( text, ',' ) ) {
            const std::string number = StringTrim( part );
            int32_t value = 0;
            std::from_chars( number.data(), number.data() + number.size(), value );
            result.push_back( std::max( value, 0 ) );
        }

        return result;
    }

    // Every value is optional, so it is possible to add more of them later.
    void readNumbers( const std::string & text, const std::initializer_list<int32_t *> & values )
    {
        const std::vector<int32_t> numbers = parseNumbers( text );

        size_t index = 0;
        for ( int32_t * value : values ) {
            if ( index < numbers.size() ) {
                *value = numbers[index];
            }
            ++index;
        }
    }

    Records loadRecords()
    {
        Records records;

        TinyConfig config( '=', '#' );
        if ( !System::IsFile( getRecordsFilePath() ) || !config.Load( getRecordsFilePath() ) ) {
            return records;
        }

        for ( const HeroInfo & hero : getHeroes() ) {
            HeroRecord & record = records.heroes[static_cast<size_t>( hero.type )];
            readNumbers( config.StrParams( hero.name ), { &record.runs, &record.wins, &record.bestFloor, &record.fastestWin, &record.mostKills, &record.totalKills } );
        }

        int32_t isVictory = 0;
        int32_t isFinished = 0;
        DailyRecord & daily = records.daily;
        readNumbers( config.StrParams( "daily run" ), { &daily.date, &daily.floor, &daily.kills, &daily.turns, &isVictory, &isFinished } );
        daily.isVictory = isVictory != 0;
        daily.isFinished = isFinished != 0;

        for ( const std::string & part : StringSplit( config.StrParams( "goals" ), ',' ) ) {
            const std::string feat = StringTrim( part );
            if ( !feat.empty() ) {
                records.feats.push_back( feat );
            }
        }

        if ( config.Exists( "real time" ) ) {
            records.isRealTime = config.IntParams( "real time" ) != 0;
        }

        for ( const std::string & part : StringSplit( config.StrParams( "story" ), ',' ) ) {
            const std::string id = StringTrim( part );
            if ( !id.empty() ) {
                records.story.push_back( id );
            }
        }
        records.isWarlockSilent = config.IntParams( "silent warlock" ) != 0;

        return records;
    }
}

Dungeon::Records & Dungeon::getRecords()
{
    static Records records = loadRecords();
    return records;
}

void Dungeon::saveRecords()
{
    const Records & records = getRecords();

    std::ostringstream os;
    os << "# Records of the dungeon" << std::endl << std::endl;

    os << "# creature = runs, wins, best floor, fastest win, most kills in one run, all kills" << std::endl;
    for ( const HeroInfo & hero : getHeroes() ) {
        const HeroRecord & record = records.getHero( hero.type );
        os << hero.name << " = " << record.runs << ", " << record.wins << ", " << record.bestFloor << ", " << record.fastestWin << ", " << record.mostKills << ", "
           << record.totalKills << std::endl;
    }

    const DailyRecord & daily = records.daily;
    os << std::endl << "# date, floor, kills, turns, is it a victory, is it finished" << std::endl;
    os << "daily run = " << daily.date << ", " << daily.floor << ", " << daily.kills << ", " << daily.turns << ", " << ( daily.isVictory ? 1 : 0 ) << ", "
       << ( daily.isFinished ? 1 : 0 ) << std::endl;

    os << std::endl << "# goals that were reached" << std::endl << "goals = ";
    for ( size_t i = 0; i < records.feats.size(); ++i ) {
        os << ( i == 0 ? "" : ", " ) << records.feats[i];
    }
    os << std::endl;

    os << std::endl << "# 1: enemies have their own clock, 0: they act only after the hero" << std::endl;
    os << "real time = " << ( records.isRealTime ? 1 : 0 ) << std::endl;

    os << std::endl << "# parts of the story that were told" << std::endl << "story = ";
    for ( size_t i = 0; i < records.story.size(); ++i ) {
        os << ( i == 0 ? "" : ", " ) << records.story[i];
    }
    os << std::endl;
    os << std::endl << "# 1: the warlock does not comment on runs" << std::endl;
    os << "silent warlock = " << ( records.isWarlockSilent ? 1 : 0 ) << std::endl;

    // The old file stays complete until the new one is ready.
    const std::string path = getRecordsFilePath();
    const std::string temporaryPath = path + ".new";
    {
        std::ofstream file( temporaryPath, std::ios::trunc );
        file << os.str();
        if ( !file.flush() ) {
            return;
        }
    }

    std::error_code error;
    std::filesystem::rename( temporaryPath, path, error );
}

Dungeon::RunReport Dungeon::registerRun( const RunSetup & setup, const World & world )
{
    Records & records = getRecords();
    HeroRecord & record = records.heroes[static_cast<size_t>( setup.heroType )];

    RunReport report;
    report.previous = record;

    ++record.runs;
    record.totalKills += world.run.kills;

    if ( world.depth > record.bestFloor ) {
        record.bestFloor = world.depth;
        report.isBestFloor = true;
    }

    if ( world.run.kills > record.mostKills ) {
        record.mostKills = world.run.kills;
        report.isMostKills = true;
    }

    if ( world.state == RunState::VICTORY ) {
        ++record.wins;

        if ( record.fastestWin == 0 || world.run.turns < record.fastestWin ) {
            record.fastestWin = world.run.turns;
            report.isFastestWin = true;
        }
    }

    report.date = setup.date;
    if ( setup.date > records.daily.date ) {
        records.daily = { setup.date, world.depth, world.run.kills, world.run.turns, world.state == RunState::VICTORY, world.state != RunState::PLAYING };
        report.isDailyResult = true;
    }

    // The first run beats nothing.
    if ( report.previous.runs == 0 ) {
        report.isBestFloor = false;
        report.isMostKills = false;
        report.isFastestWin = false;
    }

    saveRecords();

    return report;
}
