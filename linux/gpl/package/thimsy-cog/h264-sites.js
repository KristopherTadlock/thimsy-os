// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Cog adds this to YouTube's pages where the hardware decodes H.264 or VP9 (patch 0013,
// CU-BROWSER-H264, CU-VP9-9), calling it with whether it decodes VP9. A video in a codec the
// hardware does not take is said to be unsupported, so the page sends another: AV1 always; VP9
// without a decoder for it, else its 10-bit and 4:4:4 profiles alone, which stay in software.
(function (hardwareVp9) {
	"use strict";
	var codec = hardwareVp9 ?
		/codecs\s*=\s*"?[^";]*\b(av01|vp09\.0[123]|vp9\.[123])\b/i :
		/codecs\s*=\s*"?[^";]*\b(vp9|vp09|av01)\b/i;
	function no(type) {
		return /^\s*video\//i.test(type) && codec.test(type);
	}
	[window.MediaSource, window.ManagedMediaSource].forEach(function (source) {
		if (!source || !source.isTypeSupported) return;
		var real = source.isTypeSupported.bind(source);
		source.isTypeSupported = function (type) {
			return !no(String(type)) && real(type);
		};
	});
	var canPlayType = HTMLMediaElement.prototype.canPlayType;
	HTMLMediaElement.prototype.canPlayType = function (type) {
		return no(String(type)) ? "" : canPlayType.apply(this, arguments);
	};
	var capabilities = navigator.mediaCapabilities;
	if (capabilities && capabilities.decodingInfo) {
		var decodingInfo = capabilities.decodingInfo.bind(capabilities);
		capabilities.decodingInfo = function (wanted) {
			if (wanted && wanted.video && no(String(wanted.video.contentType)))
				return Promise.resolve({supported: false, smooth: false, powerEfficient: false});
			return decodingInfo(wanted);
		};
	}
})
