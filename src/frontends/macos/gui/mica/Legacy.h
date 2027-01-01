#pragma once
#import "Browser.h"
#include "gsc_viewer.hpp"

NSArray<MCMember *> *MCLegacyList(NSURL *url, const mica::gsc::ReadOptions& options);
mica::gsc::Inspection MCLegacyInspect(NSURL *url);
mica::gsc::Preview MCLegacyPreview(NSURL *url, const mica::gsc::ReadOptions& options);
// A nil destination verifies the entire image or archive.
void MCLegacyRestore(NSURL *url, BOOL archive, NSURL *destination,
                     NSArray<NSString *> *selection, const mica::gsc::ReadOptions& options);
