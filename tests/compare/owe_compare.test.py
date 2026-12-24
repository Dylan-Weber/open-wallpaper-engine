#!/usr/bin/env python3
"""Tests owe_compare.py's handling of what a reference's clock probe recorded.

    tests/compare/.venv/bin/python3 tests/compare/owe_compare.test.py
"""
import importlib.util
import json
import os
import sys
import tempfile
import threading
import time
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
spec = importlib.util.spec_from_file_location('owe_compare', os.path.join(HERE, 'owe_compare.py'))
owe_compare = importlib.util.module_from_spec(spec)
spec.loader.exec_module(owe_compare)

EVERY_FLAG = '--mouse-position --audio-spectrum --script-clock --camera-eye-log --script-start'


class MeasuredRate(unittest.TestCase):
    def test_a_reference_that_ran_fewer_updates_is_rendered_at_their_rate(self):
        # 360 updates by g_Time frame 400 (13.3 s): 27 a second
        self.assertEqual(owe_compare.measured_fps(360, 400, 30), 27)

    def test_a_reference_that_kept_up_keeps_its_frame_rate(self):
        self.assertIsNone(owe_compare.measured_fps(400, 400, 30))
        self.assertIsNone(owe_compare.measured_fps(399, 400, 30))

    def test_no_count_too_early_or_wrapped_tells_nothing(self):
        self.assertIsNone(owe_compare.measured_fps(None, 400, 30))
        self.assertIsNone(owe_compare.measured_fps(20, 25, 30))
        self.assertIsNone(owe_compare.measured_fps(700, 400, 30))


class SeriesFile(unittest.TestCase):
    def test_a_series_in_a_subfolder_gets_its_folder(self):
        with tempfile.TemporaryDirectory() as folder:
            path = owe_compare.write_series(folder, '_scratch/turn', [
                {'shot': 1, 'frame': 330, 'ssim': 1.0, 'mae': 0.0, 'changed': 0.0, 'regions': 0}])
            self.assertTrue(os.path.exists(path))


class Inputs(unittest.TestCase):
    def test_gives_the_viewer_what_the_reference_saw(self):
        inputs = {'pointer': (1.19, 1.16), 'scripts': 'started', 'date': 1793226531600, 'timezone': 420,
                  'bands': {16: {'left': [0.5] * 16, 'right': [0.25] * 16}}}
        with tempfile.TemporaryDirectory() as folder:
            arguments, env, notes = owe_compare.input_arguments(inputs, 351, EVERY_FLAG, folder)
            # one argument: a pointer outside the window is negative, which would read as an option
            self.assertIn('--mouse-position=1.1900,1.1600', arguments)
            # the scripts' clock as the scene starts: the date the reference's scripts saw, 351 frames earlier
            self.assertEqual(arguments[arguments.index('--script-clock') + 1], '%d' % (1793226531600 - 11700))
            # 420 minutes behind UTC; POSIX counts the hours the other way round
            self.assertEqual(env['TZ'], 'OWE+07:00')
            spectrum = arguments[arguments.index('--audio-spectrum') + 1]
            with open(spectrum) as f:
                self.assertEqual(json.load(f), {'16': {'left': [0.5] * 16, 'right': [0.25] * 16}})
            self.assertEqual(notes, [])

    def test_a_pointer_left_of_the_window_is_not_read_as_an_option(self):
        arguments, _, _ = owe_compare.input_arguments({'pointer': (-0.02, 0.5)}, 0, EVERY_FLAG, tempfile.gettempdir())
        self.assertIn('--mouse-position=-0.0200,0.5000', arguments)

    def test_a_time_zone_ahead_of_utc(self):
        _, env, _ = owe_compare.input_arguments({'scripts': 'started', 'date': 0, 'timezone': -330}, 0,
                                                EVERY_FLAG, tempfile.gettempdir())
        self.assertEqual(env['TZ'], 'OWE-05:30')

    def test_scripts_not_started_give_no_clock(self):
        arguments, env, _ = owe_compare.input_arguments({'pointer': (0.5, 0.5), 'scripts': 'not started'}, 79,
                                                        EVERY_FLAG, tempfile.gettempdir())
        self.assertNotIn('--script-clock', arguments)
        self.assertNotIn('TZ', env)

    def test_an_older_viewer_gets_what_it_takes(self):
        inputs = {'pointer': (0.25, 0.75), 'scripts': 'started', 'date': 5000, 'timezone': 0,
                  'bands': {64: {'left': [0.0] * 64, 'right': [0.0] * 64}}}
        arguments, env, notes = owe_compare.input_arguments(inputs, 30, '--mouse-position', tempfile.gettempdir())
        self.assertEqual(arguments, ['--mouse-position=0.2500,0.7500'])
        self.assertEqual(len(notes), 2)   # no spectrum, no script clock

    def test_a_press_the_reference_saw_is_noted(self):
        _, _, notes = owe_compare.input_arguments({'scripts': 'started', 'press': 40, 'date': 0, 'timezone': 0},
                                                  60, EVERY_FLAG, tempfile.gettempdir())
        self.assertTrue(any('press' in note for note in notes))


class CameraDelay(unittest.TestCase):
    def test_finds_the_moment_whose_eye_the_reference_shows(self):
        # the camera moves along x by 0.1 a frame: the reference at frame 100 shows the eye of frame 58
        log = ''.join('%g %g 0 12\n' % (frame / 30, frame * 0.1) for frame in range(101))
        delay, distance = owe_compare.camera_delay_from_eye_log(log, (5.8, 0.0, 12.0), 100)
        self.assertAlmostEqual(delay, 42 / 30)
        self.assertAlmostEqual(distance, 0.0)

    def test_a_camera_that_holds_takes_the_shortest_delay(self):
        # still from frame 40 on: any delay up to 60 frames shows it, the shortest is the likeliest
        log = ''.join('%g %g 0 12\n' % (frame / 30, min(frame, 40) * 0.1) for frame in range(101))
        delay, _ = owe_compare.camera_delay_from_eye_log(log, (4.0, 0.0, 12.0), 100)
        self.assertAlmostEqual(delay, 0.0)

    def test_no_log_gives_nothing(self):
        self.assertIsNone(owe_compare.camera_delay_from_eye_log('', (0, 0, 0), 10))

    def test_every_eye_the_rounding_allows_is_a_candidate(self):
        # a slow camera (0.001 a frame): the reference's eye, kept in 1/256ths, can't tell frames 54 to 61 apart
        log = ''.join('%g %g 0 12\n' % (frame / 30, frame * 0.001) for frame in range(101))
        eye = (round(0.058 * 256) / 256, 0.0, 12.0)
        delays = [round(delay * 30) for delay in owe_compare.camera_delays_near_eye(log, eye, 100)]
        self.assertIn(42, delays)
        self.assertEqual(delays, list(range(delays[0], delays[-1] + 1)))
        self.assertGreater(len(delays), 5)

    def test_a_fast_camera_has_one_candidate(self):
        log = ''.join('%g %g 0 12\n' % (frame / 30, frame * 0.1) for frame in range(101))
        self.assertEqual(owe_compare.camera_delays_near_eye(log, (5.8, 0.0, 12.0), 100), [42 / 30])

    def test_a_camera_that_holds_has_only_the_shortest_delay(self):
        # every picture from frame 40 on is the same: nothing to choose between
        log = ''.join('%g %g 0 12\n' % (frame / 30, min(frame, 40) * 0.1) for frame in range(101))
        self.assertEqual(owe_compare.camera_delays_near_eye(log, (4.0, 0.0, 12.0), 100), [0.0])

    def test_of_several_delays_the_picture_most_like_the_reference_wins(self):
        scores = {10: 0.95, 11: 0.99, 12: 0.97}
        with mock.patch.object(owe_compare, 'render', lambda name, size, viewer, frames, start, delay, *rest:
                               round(delay * 30)), \
                mock.patch.object(owe_compare.Image, 'open', lambda frame: frame), \
                mock.patch.object(owe_compare, 'compare', lambda reference, owe, tolerance, masked:
                                  ({'ssim': scores[owe]}, None, None)):
            best = owe_compare.best_camera_delay('x', mock.Mock(size=(4, 4)), 'viewer', 100, 0.0, 10,
                                                 [d / 30 for d in scores], masked=())
        self.assertAlmostEqual(best, 11 / 30)


class Floor(unittest.TestCase):
    def test_a_second_take_at_about_the_same_moment_is_a_floor(self):
        self.assertTrue(owe_compare.near_floor(0.95, {'ssim': 0.94, 'frames': [300, 302]}))
        self.assertFalse(owe_compare.near_floor(0.93, {'ssim': 0.94, 'frames': [300, 302]}))

    def test_a_second_take_at_another_moment_is_not(self):
        # the two takes' difference is then mostly what moved between them
        self.assertFalse(owe_compare.near_floor(0.98, {'ssim': 0.79, 'frames': [227, 278]}))
        self.assertFalse(owe_compare.near_floor(0.98, {'ssim': 0.79, 'frames': [227, None]}))
        self.assertFalse(owe_compare.near_floor(0.98, None))


class BarJitter(unittest.TestCase):
    # script-driven bars read the audio buffer a moment after the probe's record of it: a bar one step off is not a
    # difference in what the wallpaper draws
    regions = [{'x': 1395, 'y': 230, 'width': 17, 'height': 167, 'pixels': 2839},
               {'x': 100, 'y': 100, 'width': 300, 'height': 40, 'pixels': 9000}]

    def test_leaves_out_the_regions_no_wider_than_a_bar(self):
        left = owe_compare.without_bar_jitter(self.regions, 20)
        self.assertEqual([r['x'] for r in left], [100])

    def test_no_bar_width_leaves_every_region(self):
        self.assertEqual(owe_compare.without_bar_jitter(self.regions, 0), self.regions)


class Layout(unittest.TestCase):
    def test_finds_the_wallpapers_viewer_and_assets_in_the_repository(self):
        repo = os.path.dirname(os.path.dirname(HERE))
        self.assertEqual(owe_compare.WALLPAPERS, os.path.join(HERE, 'wallpapers'))
        self.assertEqual(owe_compare.VIEWER,
                         os.path.join(repo, 'build', 'debug', 'bin', 'owe-sceneviewer', 'SceneViewer'))
        if 'WPE_ASSETS' not in os.environ:
            self.assertEqual(owe_compare.ASSETS, os.path.join(repo, 'tests', 'assets'))


class Render(unittest.TestCase):
    def command(self, help_text, settings):
        """The viewer command render() runs for a viewer whose --help says `help_text`."""
        commands = []
        with tempfile.TemporaryDirectory() as folder, \
                mock.patch.object(owe_compare, 'OUTPUT', folder), \
                mock.patch.object(owe_compare, 'viewer_help', lambda viewer: help_text), \
                mock.patch.object(owe_compare, 'settings_of', lambda name: settings), \
                mock.patch.object(owe_compare, 'shader_cache', lambda viewer: 'cache'), \
                mock.patch.object(owe_compare, 'scene_package', lambda folder: 'scene.pkg'), \
                mock.patch.object(owe_compare.subprocess, 'run', lambda command, **kw: commands.append(command)):
            with self.assertRaises(RuntimeError):  # the fake viewer saves no picture
                owe_compare.render('w', (64, 32), 'viewer')
        return commands[0]

    def test_renders_the_frame_offscreen(self):
        command = self.command('--capture --capture-frame', {'frames': 93})
        self.assertEqual(command[command.index('--capture-frame') + 1], '93')
        self.assertEqual(command[command.index('--resolution') + 1], '64x32')

    def test_renders_at_the_frame_rate_the_reference_was_taken_at(self):
        # Wallpaper Engine's particles step differently at 20 fps or less, so a reference taken at 15 is rendered at 15
        command = self.command('--capture --capture-frame', {'fps': 15, 'frames': 454})
        self.assertEqual(command[command.index('--fps') + 1], '15')
        # the probe counts g_Time at 30 a second whatever the frame rate: 454 is 227 frames at 15
        self.assertEqual(command[command.index('--capture-frame') + 1], '227')
        command = self.command('--capture --capture-frame', {})
        self.assertEqual(command[command.index('--fps') + 1], '30')

    def test_gives_the_shadows_setting_only_to_a_viewer_that_has_it(self):
        settings = {'shadow_quality': 'medium'}
        self.assertNotIn('--shadow-quality', self.command('--capture --capture-frame', settings))
        command = self.command('--capture --capture-frame --shadow-quality', settings)
        self.assertEqual(command[command.index('--shadow-quality') + 1], 'medium')

    def test_gives_the_soft_shadows_setting_only_to_a_viewer_that_has_it(self):
        settings = {'pcss': True}
        self.assertNotIn('--pcss', self.command('--capture --capture-frame', settings))
        self.assertIn('--pcss', self.command('--capture --capture-frame --pcss', settings))
        self.assertNotIn('--pcss', self.command('--capture --capture-frame --pcss', {'pcss': False}))
        self.assertNotIn('--pcss', self.command('--capture --capture-frame --pcss', {}))


class Shots(unittest.TestCase):
    """A wallpaper whose reference is a series of pictures (reference-shot-01.png, ...), taken one after another: each
    is compared at the frame its clock probe records, as the label "name#01"."""

    def folder(self, shots, plain=True):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        root = os.path.join(folder.name, 'physics')
        os.makedirs(root)
        if plain:
            open(os.path.join(root, 'reference.png'), 'w').close()
        for shot in shots:
            open(os.path.join(root, 'reference-shot-%02d.png' % shot), 'w').close()
        return folder.name

    def test_a_label_names_its_wallpaper_folder_and_its_picture(self):
        self.assertEqual(owe_compare.folder_of('physics#07'), 'physics')
        self.assertEqual(owe_compare.folder_of('physics'), 'physics')
        with mock.patch.object(owe_compare, 'WALLPAPERS', '/w'):
            self.assertEqual(owe_compare.reference_of('physics#07'), '/w/physics/reference-shot-07.png')
            self.assertEqual(owe_compare.reference_of('physics'), '/w/physics/reference.png')

    def test_a_wallpaper_expands_to_its_pictures_in_order(self):
        with mock.patch.object(owe_compare, 'WALLPAPERS', self.folder([3, 1, 10, 2])):
            self.assertEqual(owe_compare.labels_of(['physics']),
                             ['physics', 'physics#01', 'physics#02', 'physics#03', 'physics#10'])

    def test_a_wallpaper_with_only_shots_has_no_plain_picture(self):
        with mock.patch.object(owe_compare, 'WALLPAPERS', self.folder([1, 2], plain=False)):
            self.assertEqual(owe_compare.labels_of(['physics']), ['physics#01', 'physics#02'])

    def test_one_shot_asked_for_is_the_only_one(self):
        with mock.patch.object(owe_compare, 'WALLPAPERS', self.folder([1, 2])):
            self.assertEqual(owe_compare.labels_of(['physics#02']), ['physics#02'])

    def test_a_wallpaper_without_shots_is_itself(self):
        with mock.patch.object(owe_compare, 'WALLPAPERS', self.folder([])):
            self.assertEqual(owe_compare.labels_of(['physics']), ['physics'])

    def test_settings_and_scene_are_the_wallpapers(self):
        with tempfile.TemporaryDirectory() as root:
            os.makedirs(os.path.join(root, 'physics'))
            with open(os.path.join(root, 'physics', 'compare.json'), 'w') as f:
                json.dump({'probe': True}, f)
            with mock.patch.object(owe_compare, 'WALLPAPERS', root):
                self.assertEqual(owe_compare.settings_of('physics#04'), {'probe': True})

    def test_the_series_is_one_row_a_picture_in_frame_order(self):
        results = {'physics': {'ssim': 1.0}, 'other#01': {'ssim': 0.5},
                   'physics#02': {'ssim': 0.9, 'mae': 2.0, 'changed': 0.01, 'regions': [{}],
                                  'probe': {'reference': 360, 'owe': 360}},
                   'physics#01': {'ssim': 0.99, 'mae': 1.0, 'changed': 0.0, 'regions': [],
                                  'probe': {'reference': 340, 'owe': 340}}}
        rows = owe_compare.series_rows(results, 'physics')
        self.assertEqual([row['shot'] for row in rows], [1, 2])
        self.assertEqual([row['frame'] for row in rows], [340, 360])
        self.assertEqual([row['regions'] for row in rows], [0, 1])
        self.assertEqual(owe_compare.series_rows(results, 'missing'), [])

    def test_a_frame_shown_twice_is_rendered_once(self):
        calls = []
        renders = owe_compare.Renders(2)
        self.addCleanup(renders.close)

        def render():
            calls.append(1)
            return 'frame.ppm'
        for _ in range(3):
            self.assertEqual(renders.get(('w', 340), render), 'frame.ppm')
        self.assertEqual(renders.get(('w', 341), render), 'frame.ppm')
        self.assertEqual(len(calls), 2)

    def test_the_series_is_written_as_a_csv(self):
        rows = [{'shot': 1, 'frame': 340, 'ssim': 0.99, 'mae': 1.0, 'changed': 0.0, 'regions': 0}]
        with tempfile.TemporaryDirectory() as folder:
            path = owe_compare.write_series(folder, 'physics', rows)
            with open(path) as f:
                lines = f.read().splitlines()
        self.assertEqual(lines[0], 'shot,frame,ssim,mae,changed,regions')
        self.assertEqual(lines[1], '1,340,0.9900,1.00,0.0000,0')


class Parallel(unittest.TestCase):
    """Renders run side by side, no more at once than the limit (each is a viewer with a memory cap of its own)."""

    def test_no_more_renders_at_once_than_the_limit(self):
        running, most, lock = [0], [0], threading.Lock()

        def run(command, **kwargs):
            with lock:
                running[0] += 1
                most[0] = max(most[0], running[0])
            time.sleep(0.05)
            with lock:
                running[0] -= 1
        owe_compare.set_jobs(2)
        self.addCleanup(owe_compare.set_jobs, owe_compare.default_jobs())
        with tempfile.TemporaryDirectory() as folder, \
                mock.patch.object(owe_compare, 'OUTPUT', folder), \
                mock.patch.object(owe_compare, 'viewer_help', lambda viewer: '--capture'), \
                mock.patch.object(owe_compare, 'settings_of', lambda name: {}), \
                mock.patch.object(owe_compare, 'shader_cache', lambda viewer: 'cache'), \
                mock.patch.object(owe_compare, 'scene_package', lambda folder: 'scene.pkg'), \
                mock.patch.object(owe_compare.subprocess, 'run', run):
            threads = [threading.Thread(target=lambda n=n: self.render_quietly('w%d' % n)) for n in range(6)]
            for thread in threads:
                thread.start()
            for thread in threads:
                thread.join()
        self.assertEqual(most[0], 2)

    def render_quietly(self, name):
        try:
            owe_compare.render(name, (64, 32), 'viewer')
        except RuntimeError:  # the fake viewer saves no picture
            pass

    def test_renders_given_to_the_pool_run_side_by_side(self):
        running, most, lock = [0], [0], threading.Lock()

        def render():
            with lock:
                running[0] += 1
                most[0] = max(most[0], running[0])
            time.sleep(0.05)
            with lock:
                running[0] -= 1
            return 'frame.ppm'
        renders = owe_compare.Renders(3)
        self.addCleanup(renders.close)
        futures = [renders.submit(('w', n), render) for n in range(6)]
        self.assertEqual([future.result() for future in futures], ['frame.ppm'] * 6)
        self.assertEqual(most[0], 3)

    def test_the_default_is_a_few_not_every_core(self):
        self.assertGreaterEqual(owe_compare.default_jobs(), 1)
        self.assertLessEqual(owe_compare.default_jobs(), 4)


class Presets(unittest.TestCase):
    def write(self, folder, project):
        os.makedirs(folder)
        with open(os.path.join(folder, 'project.json'), 'w') as f:
            json.dump(project, f)

    def test_a_preset_plays_its_parent_with_its_values(self):
        with tempfile.TemporaryDirectory() as root:
            parent, preset = os.path.join(root, 'parent'), os.path.join(root, 'values')
            self.write(parent, {'type': 'scene', 'file': 'scene.json'})
            self.write(preset, {'dependency': 'parent', 'preset': {'boxcolor': '1 0 0', 'boxalpha': 0.5, '_d0': None}})
            self.assertEqual(owe_compare.preset_of(preset), (parent, {'boxcolor': '1 0 0', 'boxalpha': 0.5}))
            self.assertEqual(owe_compare.scene_package(preset), os.path.join(parent, 'scene.pkg'))
            self.assertIsNone(owe_compare.preset_of(parent))


class GeneratedFiles(unittest.TestCase):
    """A wallpaper whose generated inputs (listed in its .gitignore, made by make-wallpapers.py) are missing would
    render without them; it is left out with the command that makes them."""

    def wallpaper(self, root, ignored, present):
        folder = os.path.join(root, 'videotex-x')
        os.makedirs(os.path.join(folder, 'materials'))
        with open(os.path.join(folder, 'project.json'), 'w') as f:
            json.dump({'type': 'scene', 'file': 'scene.json'}, f)
        with open(os.path.join(folder, '.gitignore'), 'w') as f:
            f.write(''.join(path + '\n' for path in ignored))
        for path in present:
            open(os.path.join(folder, path), 'w').close()

    def test_a_missing_generated_texture_leaves_the_wallpaper_out(self):
        with tempfile.TemporaryDirectory() as root:
            self.wallpaper(root, ['materials/video.tex'], [])
            with mock.patch.object(owe_compare, 'WALLPAPERS', root):
                reason = owe_compare.skipped('videotex-x')
            self.assertIn('materials/video.tex', reason)
            self.assertIn('make-wallpapers.py', reason)

    def test_present_generated_files_and_a_missing_test_sound_are_fine(self):
        with tempfile.TemporaryDirectory() as root:
            self.wallpaper(root, ['materials/video.tex', 'audio.wav', 'still.png'], ['materials/video.tex'])
            with mock.patch.object(owe_compare, 'WALLPAPERS', root):
                self.assertIsNone(owe_compare.skipped('videotex-x'))


if __name__ == '__main__':
    unittest.main()
