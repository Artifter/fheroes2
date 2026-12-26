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

#include "settings.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <sstream>
#include <utility>

#if defined( MACOS_APP_BUNDLE )
#include <CoreFoundation/CoreFoundation.h>
#endif

#include "logging.h"
#include "screen.h"
#include "serialize.h"
#include "system.h"
#include "tinyconfig.h"
#include "tools.h"
#include "translations.h"
#include "ui_language.h"
#include "version.h"

namespace
{
    enum GameOptions : uint32_t
    {
        GAME_PRICELOYALTY = 0x00000001,
        GAME_FULLSCREEN = 0x00000002,
        GAME_3D_AUDIO = 0x00000004,
        GAME_CURSOR_SOFT_EMULATION = 0x00000008
    };
}

Settings & Settings::Get()
{
    static Settings conf;

    return conf;
}

bool Settings::Read( const std::string & filePath )
{
    TinyConfig config( '=', '#' );

    if ( !config.Load( filePath ) ) {
        return false;
    }

    if ( config.Exists( "debug" ) ) {
        setDebug( config.IntParams( "debug" ) );
    }

    _gameLanguage = config.StrParams( "lang" );

    const std::string musicType = config.StrParams( "music" );
    if ( musicType == "original" ) {
        _musicType = MUSIC_MIDI_ORIGINAL;
    }
    else if ( musicType == "expansion" ) {
        _musicType = MUSIC_MIDI_EXPANSION;
    }
    else {
        _musicType = MUSIC_EXTERNAL;
    }

    if ( config.Exists( "sound volume" ) ) {
        SetSoundVolume( config.IntParams( "sound volume" ) );
    }

    if ( config.Exists( "music volume" ) ) {
        SetMusicVolume( config.IntParams( "music volume" ) );
    }

    if ( config.Exists( "window size" ) ) {
        const fheroes2::Point size = config.PointParams( "window size", { 0, 0 } );
        _windowSize = { std::max( size.x, 0 ), std::max( size.y, 0 ) };
    }

    if ( config.Exists( "game window position" ) ) {
        _windowPos = config.PointParams( "game window position", { -1, -1 } );
    }

    if ( config.Exists( "controller pointer speed" ) ) {
        _controllerPointerSpeed = std::clamp( config.IntParams( "controller pointer speed" ), 0, 100 );
    }

    // The window does not exist yet, so it is enough to remember these values.
    _setOption( GAME_FULLSCREEN, config.StrParams( "fullscreen" ) == "on" );
    _setOption( GAME_3D_AUDIO, config.StrParams( "3d audio" ) == "on" );
    _setOption( GAME_CURSOR_SOFT_EMULATION, config.StrParams( "cursor soft rendering" ) == "on" );

    return true;
}

bool Settings::Save( const std::string_view fileName ) const
{
    if ( fileName.empty() ) {
        return false;
    }

    StreamFile fileStream;
    if ( !fileStream.open( System::concatPath( System::GetConfigDirectory( "fheroes2" ), fileName ), "w" ) ) {
        return false;
    }

    const std::string data = getOptionsString();

    fileStream.putRaw( data.data(), data.size() );

    return true;
}

std::string Settings::getOptionsString() const
{
    std::string musicType{ "external" };
    if ( _musicType == MUSIC_MIDI_ORIGINAL ) {
        musicType = "original";
    }
    else if ( _musicType == MUSIC_MIDI_EXPANSION ) {
        musicType = "expansion";
    }

    std::ostringstream os;

    os << "# Configuration file of the dungeon (saved by version " ENGINE_VERSION ")" << std::endl;

    os << std::endl << "# Full screen mode: on/off" << std::endl;
    os << "fullscreen = " << ( FullScreen() ? "on" : "off" ) << std::endl;

    os << std::endl << "# Size of the window. If it is [ 0, 0 ], the best size for the screen is chosen" << std::endl;
    os << "window size = [ " << _windowSize.width << ", " << _windowSize.height << " ]" << std::endl;

    os << std::endl << "# Position of the window" << std::endl;
    os << "game window position = [ " << _windowPos.x << ", " << _windowPos.y << " ]" << std::endl;

    os << std::endl << "# Music type: original, expansion, external" << std::endl;
    os << "music = " << musicType << std::endl;

    os << std::endl << "# Sound volume: 0 - 10" << std::endl;
    os << "sound volume = " << _soundVolume << std::endl;

    os << std::endl << "# Music volume: 0 - 10" << std::endl;
    os << "music volume = " << _musicVolume << std::endl;

    os << std::endl << "# 3D audio: on/off" << std::endl;
    os << "3d audio = " << ( is3DAudioEnabled() ? "on" : "off" ) << std::endl;

    os << std::endl << "# Game language (an empty value means English)" << std::endl;
    os << "lang = " << _gameLanguage << std::endl;

    os << std::endl << "# Controller pointer speed: 0 - 100" << std::endl;
    os << "controller pointer speed = " << _controllerPointerSpeed << std::endl;

    os << std::endl << "# Cursor software rendering: on/off" << std::endl;
    os << "cursor soft rendering = " << ( isCursorSoftwareEmulationEnabled() ? "on" : "off" ) << std::endl;

    os << std::endl << "# Print debug messages (only for development, see src/engine/logging.h for possible values)" << std::endl;
    os << "debug = " << Logging::getDebugLevel() << std::endl;

    return os.str();
}

bool Settings::setGameLanguage( const std::string & language )
{
    fheroes2::updateAlphabet( language );

    _gameLanguage = language;

    if ( _gameLanguage.empty() ) {
        Translation::reset();
        return true;
    }

    // First, let's see if the translation for the requested language is already cached
    if ( const auto [isCached, isSet] = Translation::setLanguage( language ); isCached ) {
        return isSet;
    }

    const std::string fileName = std::string( _gameLanguage ).append( ".mo" );
#if defined( MACOS_APP_BUNDLE )
    const ListFiles translations = Settings::FindFiles( "translations", fileName, false );
#else
    const ListFiles translations = Settings::FindFiles( System::concatPath( "files", "lang" ), fileName, false );
#endif

    if ( translations.empty() ) {
        ERROR_LOG( "Translation file " << fileName << " was not found." )
    }

    // If the translation for this language could not be loaded, it will still remain in the cache as invalid
    return Translation::setLanguage( language, translations.empty() ? std::string_view{} : translations.back() );
}

void Settings::SetProgramPath( const char * path )
{
    if ( path == nullptr ) {
        return;
    }

    _programPath = path;
}

const std::vector<std::string> & Settings::GetRootDirs()
{
    static const std::vector<std::string> rootDirs = []() {
        std::vector<std::string> result;

#ifdef FHEROES2_DATA
        // Macro-defined path.
        result.emplace_back( EXPANDDEF( FHEROES2_DATA ) );
#endif

#if defined( __IPHONEOS__ )
        // IOS application should have all resources within the application folder.
        result.emplace_back( "." );
#endif

        // Environment variable.
        const char * dataEnvPath = getenv( "FHEROES2_DATA" );
        if ( dataEnvPath != nullptr && std::find( result.begin(), result.end(), dataEnvPath ) == result.end() ) {
            result.emplace_back( dataEnvPath );
        }

        // The location of the application.
        std::string appPath = System::GetParentDirectory( Settings::Get()._programPath );
        if ( std::find( result.begin(), result.end(), appPath ) == result.end() ) {
            result.emplace_back( std::move( appPath ) );
        }

        // OS specific directories.
        System::appendOSSpecificDirectories( result );

#if defined( MACOS_APP_BUNDLE )
        // macOS app bundle Resources directory
        char resourcePath[PATH_MAX];

        CFURLRef resourcesURL = CFBundleCopyResourcesDirectoryURL( CFBundleGetMainBundle() );
        if ( CFURLGetFileSystemRepresentation( resourcesURL, TRUE, reinterpret_cast<UInt8 *>( resourcePath ), PATH_MAX )
             && std::find( result.begin(), result.end(), resourcePath ) == result.end() ) {
            result.emplace_back( resourcePath );
        }
        else {
            ERROR_LOG( "Unable to get app bundle path" )
        }
        CFRelease( resourcesURL );
#endif

        // User config directory.
        std::string configPath = System::GetConfigDirectory( "fheroes2" );
        if ( std::find( result.begin(), result.end(), configPath ) == result.end() ) {
            result.emplace_back( std::move( configPath ) );
        }

        // User data directory.
        std::string dataPath = System::GetDataDirectory( "fheroes2" );
        if ( std::find( result.begin(), result.end(), dataPath ) == result.end() ) {
            result.emplace_back( std::move( dataPath ) );
        }

        // Remove all paths that are not directories. Empty path should not be removed because it in fact means the current directory.
        result.erase( std::remove_if( result.begin(), result.end(), []( const std::string & path ) { return !path.empty() && !System::IsDirectory( path ); } ),
                      result.end() );

        return result;
    }();

    return rootDirs;
}

ListFiles Settings::FindFiles( const std::string & prefixDir, const std::string & fileNameFilter, const bool exactMatch )
{
    ListFiles res;

    for ( const std::string & dir : GetRootDirs() ) {
        const std::string path = !prefixDir.empty() ? System::concatPath( dir, prefixDir ) : dir;

        if ( System::IsDirectory( path ) ) {
            if ( exactMatch ) {
                res.FindFileInDir( path, fileNameFilter );
            }
            else {
                res.ReadDir( path, fileNameFilter );
            }
        }
    }

    return res;
}

bool Settings::findFile( const std::string & internalDirectory, const std::string & fileName, std::string & fullPath )
{
    std::string tempPath;

    for ( const std::string & rootDir : GetRootDirs() ) {
        tempPath = System::concatPath( rootDir, internalDirectory );
        tempPath = System::concatPath( tempPath, fileName );
        if ( System::IsFile( tempPath ) ) {
            fullPath.swap( tempPath );
            return true;
        }
    }

    return false;
}

std::string Settings::GetLastFile( const std::string & prefix, const std::string & name )
{
    const ListFiles & files = FindFiles( prefix, name, true );
    return files.empty() ? name : files.back();
}

bool Settings::FullScreen() const
{
    return _options.Modes( GAME_FULLSCREEN );
}

void Settings::setFullScreen( const bool enable )
{
    _setOption( GAME_FULLSCREEN, enable );
}

bool Settings::isPriceOfLoyaltySupported() const
{
    return _options.Modes( GAME_PRICELOYALTY );
}

void Settings::EnablePriceOfLoyaltySupport( const bool set )
{
    _setOption( GAME_PRICELOYALTY, set );

    if ( !set && _musicType == MUSIC_MIDI_EXPANSION ) {
        _musicType = MUSIC_MIDI_ORIGINAL;
    }
}

bool Settings::is3DAudioEnabled() const
{
    return _options.Modes( GAME_3D_AUDIO );
}

bool Settings::isCursorSoftwareEmulationEnabled() const
{
    return _options.Modes( GAME_CURSOR_SOFT_EMULATION );
}

void Settings::setCursorSoftwareEmulation( const bool enable )
{
    _setOption( GAME_CURSOR_SOFT_EMULATION, enable );
}

void Settings::SetSoundVolume( const int volume )
{
    _soundVolume = std::clamp( volume, 0, 10 );
}

void Settings::SetMusicVolume( const int volume )
{
    _musicVolume = std::clamp( volume, 0, 10 );
}

void Settings::setDebug( int debug )
{
    switch ( debug ) {
    case 0:
        debug = DBG_ALL_WARN;
        break;
    case 1:
        debug = DBG_ALL_INFO;
        break;
    case 2:
        debug = DBG_ALL_TRACE;
        break;
    case 3:
        debug = DBG_ENGINE_TRACE;
        break;
    default:
        break;
    }

#ifndef WITH_DEBUG
    debug &= ~DBG_DEVEL;
#endif

    Logging::setDebugLevel( debug );
}

void Settings::_setOption( const uint32_t option, const bool enable )
{
    if ( enable ) {
        _options.SetModes( option );
    }
    else {
        _options.ResetModes( option );
    }
}
