// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Cog adds this to YouTube's pages where the hardware decodes H.264 and not VP9 (patch 0013,
// CU-BROWSER-H264). A video in VP9 or AV1 is said to be unsupported, so the page sends H.264.
(function () {
	"use strict";
	var codec = /codecs\s*=\s*"?[^";]*\b(vp9|vp09|av01)\b/i;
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
}());
