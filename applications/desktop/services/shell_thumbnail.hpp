#pragma once
#include <QStringList>

// Browser-only thumbnail helper entry. Never used as analysis evidence.
int run_library_thumbnail(const QStringList& arguments);
int run_library_thumbnail_server();
int run_library_analysis(const QStringList& arguments);
