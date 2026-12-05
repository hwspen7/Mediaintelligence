#pragma once
#include <QIcon>
#include <QColor>

enum class DesktopGlyph { Home, Duplicate, Image, Audio, Files, Settings, Folder, Arrow, Scan, Review, Compare, Video, Archive, Rename, Recovery, Sort, View, AudioCover, Disk, Analysis };
QIcon desktop_icon(DesktopGlyph glyph,const QColor& ink=QColor("#414b5b"),const QColor& background=QColor("#f6f1f1"));
