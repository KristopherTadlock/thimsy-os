/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

/*
 * thimsy-eq's <log/log.h>: nano/GammaEqDsp.h includes it but logs nothing. The plugin runs inside
 * every program that plays sound, so these write nothing either: a game's stderr is not ours.
 */
#ifndef THIMSYEQ_LOG_LOG_H
#define THIMSYEQ_LOG_LOG_H

#define ALOGV(...) ((void)0)
#define ALOGD(...) ((void)0)
#define ALOGI(...) ((void)0)
#define ALOGW(...) ((void)0)
#define ALOGE(...) ((void)0)

#endif /* THIMSYEQ_LOG_LOG_H */
