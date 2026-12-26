/***************************************************************************
 *   fheroes2: https://github.com/ihhub/fheroes2                           *
 *   Copyright (C) 2019 - 2026                                             *
 *                                                                         *
 *   Free Heroes2 Engine: http://sourceforge.net/projects/fheroes2         *
 *   Copyright (C) 2009 by Andrey Afletdinov <fheroes2@gmail.com>          *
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

#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "bitmodes.h"
#include "dir.h"
#include "math_base.h"

enum MusicSource
{
    MUSIC_MIDI_ORIGINAL,
    MUSIC_MIDI_EXPANSION,
    MUSIC_EXTERNAL
};

class Settings
{
public:
    // This file must not have the same name as the file of the original fheroes2 project because it contains a different set of options.
    static constexpr const char * configFileName = "fheroes2_dungeon.cfg";

    Settings( const Settings & ) = delete;
    Settings & operator=( const Settings & ) = delete;

    ~Settings() = default;

    static Settings & Get();

    bool Read( const std::string & filePath );
    bool Save( const std::string_view fileName ) const;

    std::string getOptionsString() const;

    const std::string & getGameLanguage() const
    {
        return _gameLanguage;
    }

    bool setGameLanguage( const std::string & language );

    // The size of the window when the game is not in the full screen mode. It is empty if it has never been selected.
    const fheroes2::Size & getWindowSize() const
    {
        return _windowSize;
    }

    void setWindowSize( const fheroes2::Size & size )
    {
        _windowSize = size;
    }

    const fheroes2::Point & getSavedWindowPos() const
    {
        return _windowPos;
    }

    void setStartWindowPos( const fheroes2::Point & pos )
    {
        _windowPos = pos;
    }

    bool FullScreen() const;
    void setFullScreen( const bool enable );

    bool isPriceOfLoyaltySupported() const;
    void EnablePriceOfLoyaltySupport( const bool set );

    bool is3DAudioEnabled() const;

    bool isCursorSoftwareEmulationEnabled() const;
    void setCursorSoftwareEmulation( const bool enable );

    int SoundVolume() const
    {
        return _soundVolume;
    }

    int MusicVolume() const
    {
        return _musicVolume;
    }

    // Volumes are in the range of 0 - 10.
    void SetSoundVolume( const int volume );
    void SetMusicVolume( const int volume );

    MusicSource MusicType() const
    {
        return _musicType;
    }

    int controllerPointerSpeed() const
    {
        return _controllerPointerSpeed;
    }

    void SetProgramPath( const char * path );

    static const std::vector<std::string> & GetRootDirs();

    static ListFiles FindFiles( const std::string & prefixDir, const std::string & fileNameFilter, const bool exactMatch );
    static bool findFile( const std::string & internalDirectory, const std::string & fileName, std::string & fullPath );
    static std::string GetLastFile( const std::string & prefix, const std::string & name );

private:
    Settings() = default;

    static void setDebug( int debug );

    void _setOption( const uint32_t option, const bool enable );

    BitModes _options;

    fheroes2::Size _windowSize;
    fheroes2::Point _windowPos{ -1, -1 };

    std::string _programPath;
    std::string _gameLanguage;

    int _soundVolume{ 6 };
    int _musicVolume{ 6 };
    MusicSource _musicType{ MUSIC_EXTERNAL };
    int _controllerPointerSpeed{ 10 };
};
