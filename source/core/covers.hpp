// SPDX-License-Identifier: GPL-3.0-or-later
// Relay NX — a title's cover, kept on the card.
//
// The catalogue names a cover for every game, as a WebP picture on the same
// site. A list of those is drawn from thumbnails rather than the originals: the
// picture is fetched once, decoded once, scaled down to a thumbnail and kept as
// plain pixels, which any later page of the catalogue reads in one go.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace relay::covers
{

/// A thumbnail's side: square, and small enough to draw from memory.
constexpr int SIZE = 256;

/// Where a title's thumbnail lives on the card.
std::string pathFor(const std::string& titleId);

/// Whether the thumbnail is already kept.
bool ready(const std::string& titleId);

/// Fetches the cover at `url` if needed, decodes it and keeps the thumbnail.
/// Blocking: run it off the frame. `pixels` is SIZE × SIZE × 4 RGBA.
bool load(const std::string& titleId, const std::string& url, std::vector<unsigned char>& pixels);

/// Reads a kept thumbnail back. `pixels` is SIZE × SIZE × 4 RGBA.
bool read(const std::string& titleId, std::vector<unsigned char>& pixels);

/// A cover for a title with no artwork of its own: the one another catalogue
/// has for the same title id. Empty when none is known.
std::string artFor(const std::string& titleId);

/// Keeps `titleId -> url` for the titles a catalogue brought artwork for, so a
/// source without pictures still has them.
void rememberArt(const std::string& titleId, const std::string& url);

/// Takes in a cover folder another console filled: every file in
/// `cache/covers-import` that the cache lacks is moved into it. Called once at
/// start-up, so moving a whole catalogue's covers to a second Switch is a copy.
void importFolder();

/// Decodes a WebP picture and scales it to a square thumbnail, centre-cropped.
bool thumbnails(const std::vector<unsigned char>& webp, std::vector<unsigned char>& pixels);

} // namespace relay::covers
