# Play profile (installer/launch.json) -> the SM2VR_* environment the DLL reads at startup.
# This must produce exactly what scripts/run-ordinary-headset.ps1 sets for the same switches;
# tests/test_installer_profile.py compares the two through that script's -PrintEnv.

# Set for every stereo launch by run-ordinary-headset.ps1. Which of these play needs and which are
# diagnostics is still to be tested in the headset (docs/INSTALLER_PLAN.md, open question 3).
$Sm2OrdinaryFlags = @('OBSERVER','SECOND_CAMERA','PAIR_COLOUR','PAIR_RETENTION','PRIVATE_DLSS','NATIVE_PACKET','TEMPORAL_PROBE','NATIVE_CREATE','NATIVE_BLOOM','TAA','CONSECUTIVE','FAULT_POD','SHARED_GRADING','SHARED_SHARPEN_EXPOSURE','SKIP_LATE_EFFECT','DISABLE_EARLY_EFFECT','HEADSET')

function Read-Sm2Profile([string]$Path) {
    $p = [IO.File]::ReadAllText($Path) | ConvertFrom-Json
    if ($p.schema -ne 1) { throw "Unsupported launch profile schema: $($p.schema)" }
    if ($p.runtime -cnotin @('OpenXR', 'OpenVR')) { throw "launch.json runtime must be OpenXR or OpenVR (got '$($p.runtime)')." }
    if ($p.gestures -and -not $p.controls) { throw 'launch.json: gestures needs controls.' }
    foreach ($name in 'upright_torso', 'compact_hud', 'keep_head_visible', 'photo_native_pose', 'guard_guide', 'haptics', 'left_handed', 'two_hand_aim', 'photo_posing', 'alternative_controls') {
        if ($p.$name -and -not $p.controls) { throw "launch.json: $name needs controls." }
    }
    # left_handed: weapons, holsters and buttons change hands; OpenXR only (docs/LEFT_HANDED.md).
    if ($p.left_handed -and $p.runtime -ne 'OpenXR') { throw 'launch.json: left_handed needs runtime OpenXR.' }
    if ($p.left_handed_keep_sticks -and -not $p.left_handed) { throw 'launch.json: left_handed_keep_sticks needs left_handed.' }
    # thumbs_up: play (default when absent), photo or off (docs/THUMBS_UP_2026-10-26.md).
    if ($null -ne $p.thumbs_up -and $p.thumbs_up -cnotin @('play', 'photo', 'off')) { throw "launch.json thumbs_up must be play, photo or off (got '$($p.thumbs_up)')." }
    if ($null -ne $p.thumbs_up -and $p.thumbs_up -ne 'play' -and -not $p.controls) { throw 'launch.json: thumbs_up needs controls.' }
    if ($p.haptics -and ([double]$p.haptics_gain -lt 0 -or [double]$p.haptics_gain -gt 2)) { throw 'launch.json: haptics_gain must be 0-2.' }
    if ($p.grenade_aim -and -not $p.gestures) { throw 'launch.json: grenade_aim needs gestures.' }
    if ([int]$p.snap_degrees -le 0 -or [int]$p.snap_degrees -gt 90) { throw 'launch.json: snap_degrees must be 1-90.' }
    # turn: snap (default when absent) or smooth, at smooth_turn_speed degrees/s (docs/CONTROLS.md).
    if ($null -ne $p.turn -and $p.turn -cnotin $Sm2Turns.Keys) { throw "launch.json turn must be snap or smooth (got '$($p.turn)')." }
    if ($null -ne $p.smooth_turn_speed -and ([double]$p.smooth_turn_speed -lt 30 -or [double]$p.smooth_turn_speed -gt 360)) { throw 'launch.json: smooth_turn_speed must be 30-360.' }
    return $p
}

# Right stick turning, from the app's Turning box (settings.json), like the main hand below.
$Sm2Turns = [ordered]@{ snap = 'Snap'; smooth = 'Smooth' }
# Speed: the box beside it, degrees/s; nothing chosen leaves the profile's smooth_turn_speed.
$Sm2TurnSpeeds = @{ Minimum = 30; Maximum = 360; Default = 120 }
function Set-Sm2Turn($Profile, [string]$Turn, $Speed) {
    if ($Turn) {
        if ($Turn -cnotin $Sm2Turns.Keys) { throw "settings.json turn must be snap or smooth (got '$Turn')." }
        $Profile | Add-Member -Force NoteProperty turn $Turn
    }
    if ($null -ne $Speed -and "$Speed" -ne '') {
        $value = 0.0
        if (-not [double]::TryParse([string]$Speed, [Globalization.NumberStyles]::Float, [Globalization.CultureInfo]::InvariantCulture, [ref]$value) -or
            $value -lt $Sm2TurnSpeeds.Minimum -or $value -gt $Sm2TurnSpeeds.Maximum) { throw "settings.json turn_speed must be $($Sm2TurnSpeeds.Minimum)-$($Sm2TurnSpeeds.Maximum) (got '$Speed')." }
        $Profile | Add-Member -Force NoteProperty smooth_turn_speed $value
    }
    return $Profile
}

# Right stick up/down tilts the shoulder and chase views (issue #18), from the app's "Right stick
# tilts view" box (settings.json). Off unless chosen: an artificial pitch is a strong motion-sickness
# trigger. Nothing chosen leaves the profile as it is.
function Set-Sm2StickPitch($Profile, $StickPitch) {
    if ($null -eq $StickPitch -or "$StickPitch" -eq '') { return $Profile }
    if ($StickPitch -isnot [bool]) { throw "settings.json stick_pitch must be true or false (got '$StickPitch')." }
    $Profile | Add-Member -Force NoteProperty stick_pitch $StickPitch
    return $Profile
}

# The alternative control scheme (docs/ALTERNATIVE_CONTROLS.md), from the app's "Alternative control scheme" box
# (settings.json). Off unless chosen. The launcher also picks the data pack whose hints match.
function Set-Sm2AlternativeControls($Profile, $Alternative) {
    if ($null -eq $Alternative -or "$Alternative" -eq '') { return $Profile }
    if ($Alternative -isnot [bool]) { throw "settings.json alternative_controls must be true or false (got '$Alternative')." }
    $Profile | Add-Member -Force NoteProperty alternative_controls $Alternative
    return $Profile
}

# Verbose flat-fallback and readiness-gate logging (FlatFallbackDiagnostic.h, issue #4), from the
# app's "Diagnostic logging" box (settings.json). Off unless chosen.
function Set-Sm2DiagnosticLog($Profile, $DiagnosticLog) {
    if ($null -eq $DiagnosticLog -or "$DiagnosticLog" -eq '') { return $Profile }
    if ($DiagnosticLog -isnot [bool]) { throw "settings.json diagnostic_log must be true or false (got '$DiagnosticLog')." }
    $Profile | Add-Member -Force NoteProperty diagnostic_log $DiagnosticLog
    return $Profile
}

# The player's main hand, from the app's Main hand box (settings.json). The app's settings stay
# when an update replaces the package, launch.json with it. Nothing chosen leaves the profile as it is.
$Sm2MainHands = [ordered]@{ right = 'Right'; left = 'Left'; left_sticks = 'Left, walk on left stick' }
function Set-Sm2MainHand($Profile, [string]$Hand) {
    if (-not $Hand) { return $Profile }
    if ($Hand -cnotin $Sm2MainHands.Keys) { throw "settings.json main_hand must be right, left or left_sticks (got '$Hand')." }
    if ($Hand -ne 'right' -and $Profile.runtime -ne 'OpenXR') { throw 'Left-handed play needs OpenXR (launch.json runtime).' }
    $Profile | Add-Member -Force NoteProperty left_handed ($Hand -ne 'right')
    $Profile | Add-Member -Force NoteProperty left_handed_keep_sticks ($Hand -eq 'left_sticks')
    return $Profile
}

# The app's "Play as Dreadnought" box (settings.json): only a real true counts, and only in a package that has
# the Dreadnought. A setting left by a local build does nothing in a release.
function Test-Sm2Dreadnought($Settings, $Package) { [bool]($Package.Dreadnought -and $Settings -and $Settings.dreadnought -is [bool] -and $Settings.dreadnought) }

# Returns @{ Env = ordered name->value; Files = ordered path->content } for one launch.
# The caller creates DumpDirectory, writes Files, then sets Env.
# -Chase: the game's own chase camera with a gamepad (run-ordinary-headset.ps1 -ChaseCam). The
# profile's runtime, shadows and trace still apply; its motion controls and gestures do not.
# -Dreadnought: in first person the walker's own scale and eye placement (docs/DREADNOUGHT.md).
function ConvertTo-Sm2Launch {
    param([Parameter(Mandatory)]$Profile, [Parameter(Mandatory)][string]$ConfigDirectory, [Parameter(Mandatory)][string]$DumpDirectory, [switch]$Chase, [switch]$Dreadnought)
    $e = [ordered]@{}; $files = [ordered]@{}
    foreach ($name in $Sm2OrdinaryFlags) { $e['SM2VR_ORDINARY_' + $name] = '1' }
    if ($Profile.runtime -eq 'OpenXR') { $e['SM2VR_OPENXR'] = '1' } else { $e['SM2VR_OPENVR'] = '1' }
    $e['SM2VR_STEREO'] = '1'
    $e['SM2VR_CALIBRATION'] = Join-Path $ConfigDirectory $(if ($Dreadnought -and -not $Chase) { 'dreadnought.calibration' } else { 'index.calibration' })
    $e['SM2VR_CAMERA_CONFIG'] = Join-Path $ConfigDirectory 'index_camera_modes.calibration'
    $e['SM2VR_ORDINARY_DUMP_DIR'] = $DumpDirectory
    $e['SM2VR_ORDINARY_SHADING_CONTROL'] = Join-Path $DumpDirectory 'shading.txt'
    $files[$e['SM2VR_ORDINARY_SHADING_CONTROL']] = $(if ($Profile.native_shadows) { 'light_union' } else { 'light_union_shadow_refresh' })
    # One sun-shadow fit for both eyes (docs/validation/shared-shadow-fit-2026-12-12.md); native_shadows keeps the game's reuse.
    if ($Profile.shared_shadows -and -not $Profile.native_shadows) {
        $e['SM2VR_DIAG_SHADOW_REFRESH_CONTROL'] = Join-Path $DumpDirectory 'shadow_refresh.txt'
        $files[$e['SM2VR_DIAG_SHADOW_REFRESH_CONTROL']] = 'shared'
    }
    # The right eye's view takes the HDR core's index-0 eye adaptation (NativeAdaptationMirror.h), as in the dev launcher.
    $e['SM2VR_ADAPTATION_MIRROR'] = '1'
    if ($Chase) {
        $e['SM2VR_CHASE_CAM'] = '1'
        # The game's aim ray, read only (no motion controls steer it): the crosshair goes to where the
        # shots land, at that depth, instead of a plane 1.5 m ahead (docs/THIRD_PERSON.md, 17 Dec).
        $e['SM2VR_WEAPON_AIM'] = '1'
        # The game's HUD, prompt and markers in the headset, as in first person.
        if ($Profile.compact_hud) { $e['SM2VR_NATIVE_HUD'] = '1' }
    }
    if ($Profile.controls -and -not $Chase) {
        $e['SM2VR_CONTROLLERS'] = '1'
        $e['SM2VR_ACTION_MANIFEST'] = Join-Path $ConfigDirectory 'vr_actions.json'
        if ($Profile.runtime -eq 'OpenXR') { $e['SM2VR_OPENXR_GRIP_CALIBRATION'] = Join-Path $ConfigDirectory 'openxr_index_grip.calibration' }
        $e['SM2VR_SNAP_DEGREES'] = [string][int]$Profile.snap_degrees
        if ($Profile.turn -eq 'smooth') { $e['SM2VR_SMOOTH_TURN'] = '1' }
        $e['SM2VR_SMOOTH_TURN_SPEED'] = $(if ($null -ne $Profile.smooth_turn_speed) { ([double]$Profile.smooth_turn_speed).ToString([Globalization.CultureInfo]::InvariantCulture) } else { '120' })
        $e['SM2VR_HANDS'] = '1'
        $e['SM2VR_HANDS_CALIBRATION'] = Join-Path $ConfigDirectory 'index_hands_accepted.calibration'
        if (-not $Profile.keep_head_visible) { $e['SM2VR_HIDE_HEAD'] = '1' }
        if ($Profile.left_handed) { $e['SM2VR_LEFT_HANDED'] = '1' }
        if ($Profile.left_handed_keep_sticks) { $e['SM2VR_LEFT_HANDED_KEEP_STICKS'] = '1' }
        if ($Profile.alternative_controls) { $e['SM2VR_ALT_CONTROLS'] = '1' }
        # Photo mode freezes the player's arm and finger pose unless the game's own was chosen (docs/VIEWER_MODE.md).
        if ($Profile.photo_native_pose) { $e['SM2VR_PHOTO_NATIVE_POSE'] = '1' }
        # Joint posing in photo mode: grab a joint with a trigger and turn it (docs/PHOTO_POSE_EDITOR.md).
        if ($Profile.photo_posing) {
            $e['SM2VR_POSE_EDITOR'] = '1'
            $e['SM2VR_POSE_EDITOR_CONFIG'] = Join-Path $ConfigDirectory 'index_pose_editor.calibration'
        }
        # Thumbs-up: play unless the profile asks for photo-only or off.
        if ($null -ne $Profile.thumbs_up -and $Profile.thumbs_up -ne 'play') { $e['SM2VR_THUMBS_UP'] = [string]$Profile.thumbs_up }
        if ($Profile.upright_torso) { $e['SM2VR_UPRIGHT_TORSO'] = '1' }
        # Game rumble on the controllers (docs/HAPTICS.md; the DLL plays it on OpenXR only).
        if ($Profile.haptics) {
            $e['SM2VR_HAPTICS'] = '1'
            $e['SM2VR_HAPTICS_GAIN'] = ([double]$Profile.haptics_gain).ToString([Globalization.CultureInfo]::InvariantCulture)
        }
        $e['SM2VR_BODY_FOLLOW'] = '1'
        $e['SM2VR_WEAPON_AIM'] = '1'
        if ($Profile.two_hand_aim) { $e['SM2VR_TWO_HAND_AIM'] = '1' }
        $e['SM2VR_WEAPON_CONFIG'] = Join-Path $ConfigDirectory 'index_weapon.calibration'
        if ($Profile.chainsword_rev) { $e['SM2VR_CHAINSAW_REV'] = '1' }
        if ($Profile.compact_hud) { $e['SM2VR_NATIVE_HUD'] = '1' }
        if ($Profile.gaze_camera) {
            $e['SM2VR_GAZE_CAMERA'] = '1'
            $e['SM2VR_GAZE_CAMERA_CONFIG'] = Join-Path $ConfigDirectory 'index_gaze_camera.calibration'
        }
        if ($Profile.guard_guide) {
            $e['SM2VR_GUARD_GUIDE'] = '1'
            $e['SM2VR_GUARD_GUIDE_CONFIG'] = Join-Path $ConfigDirectory 'index_guard_guide.calibration'
        }
        $e['SM2VR_SWING_MELEE'] = '1'
        $e['SM2VR_SWING_CONFIG'] = Join-Path $ConfigDirectory 'index_swing.calibration'
        $e['SM2VR_HOLSTERS'] = '1'
        $e['SM2VR_HOLSTER_CONFIG'] = Join-Path $ConfigDirectory 'index_holster.calibration'
    }
    if ($Profile.gestures -and -not $Chase) {
        $e['SM2VR_GUARD'] = '1'
        $e['SM2VR_GUARD_CONFIG'] = Join-Path $ConfigDirectory 'index_guard.calibration'
        $e['SM2VR_LEFT_PUSH'] = '1'
        $e['SM2VR_GRENADE_GESTURE'] = '1'
        $e['SM2VR_GRENADE_CONFIG'] = Join-Path $ConfigDirectory 'index_grenade.calibration'
        if ($Profile.grenade_aim) {
            $e['SM2VR_GRENADE_AIM'] = '1'
            $e['SM2VR_GRENADE_NATIVE_PROBE'] = '1'
            $e['SM2VR_GRENADE_AIM_CONFIG'] = Join-Path $ConfigDirectory 'index_grenade_aim.calibration'
        }
    }
    # Shoulder (F8) and chase follow the right stick's pitch instead of staying level (docs/THIRD_PERSON.md).
    if ($Profile.stick_pitch -and ($Chase -or $Profile.controls)) { $e['SM2VR_STICK_PITCH'] = '1' }
    if ($Profile.diagnostic_log) { $e['SM2VR_DIAG_FALLBACK_LOG'] = '1' }
    if ($Profile.trace) { $e['SM2VR_TRACE'] = '1' }
    return @{ Env = $e; Files = $files }
}
