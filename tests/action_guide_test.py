"""tools/action_guide.py controls_pointed: which control each Special Controls callout points at, by the three controller
types' vote, and the shoulder outline that decides between a bumper and a trigger. The tips here are made up: no game
files. Run with .venv: python tests/action_guide_test.py"""
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import action_guide  # noqa: E402

KINDS = ('console', 'grip', 'pro')


class FakeTips:
    """The parts of action_guide.Tips controls_pointed reads. flan: {'near': {(frame, circle): (control, distance)},
    'shown': {(pane, frame)}}"""

    def __init__(self, flyt, flan, kind):
        self.kind, self.near, self.shown = kind, flan['near'], flan['shown']
        self.frames = sorted({f for f, _ in self.near} | {f for _, f in self.shown})
        self.anim = type('Anim', (), {'curves': {(c, 'FLPA', action_guide.TRANS_X) for c in action_guide.CALLOUTS}})()
        self.static = {name: None for name, _ in self.shown}

    def visible(self, name, frame):
        return (name, frame) in self.shown


def outline(number, kind, shoulder):
    return f'P_Guide{number}{action_guide.OUTLINES[kind]}_{shoulder}_00'


class ControlsPointedTest(unittest.TestCase):
    def setUp(self):
        self.saved = action_guide.Tips, action_guide.nearest
        action_guide.Tips = FakeTips
        action_guide.nearest = lambda t, circle, f: t.near.get((f, circle), ('A', 1e9))
        self.flans = {k: {'near': {}, 'shown': set()} for k in KINDS}

    def tearDown(self):
        action_guide.Tips, action_guide.nearest = self.saved

    def vote(self, frame, circle, **controls):
        """Each type's (control, distance) for the circle, and the circle shown in that frame"""
        for kind, vote in controls.items():
            self.flans[kind]['near'][(frame, circle)] = vote if isinstance(vote, tuple) else (vote, 5.0)
            self.flans[kind]['shown'].add((circle, frame))

    def outlines(self, frame, number, *shoulders, kind='pro'):
        for s in shoulders:
            self.flans[kind]['shown'].add((outline(number, kind, s), frame))

    def pointed(self):
        return action_guide.controls_pointed(None, self.flans)

    def test_two_of_three_win_and_a_tie_goes_to_the_pro_controller(self):
        self.vote(0, 'N_Guide1L_00', console='A', grip='A', pro='B')
        self.vote(1, 'N_Guide1L_00', console='A', pro='B')
        out = self.pointed()
        self.assertEqual(out[(0, 'N_Guide1L_00')], 'A')
        self.assertEqual(out[(1, 'N_Guide1L_00')], 'B')

    def test_a_circle_far_from_every_control_points_at_none(self):
        far = ('A', action_guide.NEAR + 1)
        self.vote(0, 'N_Guide1L_00', console=far, grip=far, pro=far)
        self.assertNotIn((0, 'N_Guide1L_00'), self.pointed())

    def test_the_bumper_outline_overrides_a_trigger_vote(self):
        # the callout is nearest ZR on every picture, but the tip outlines the bumper: it points at R
        self.vote(0, 'N_Guide1L_00', console='ZR', grip='ZR', pro='ZR')
        self.outlines(0, 1, 'R')
        # the outlines come as R and ZR on the left too: they tell a bumper from a trigger, the vote tells the side
        self.vote(1, 'N_Guide1L_00', console='ZL', grip='ZL', pro='ZL')
        self.outlines(1, 1, 'R')
        self.vote(2, 'N_Guide1L_00', console='L', grip='L', pro='L')
        self.outlines(2, 1, 'ZR', kind='grip')
        out = self.pointed()
        self.assertEqual([out[(f, 'N_Guide1L_00')] for f in (0, 1, 2)], ['R', 'L', 'ZL'])

    def test_the_outline_does_not_decide_when_it_cannot(self):
        # both shoulders outlined
        self.vote(0, 'N_Guide1L_00', console='ZR', grip='ZR', pro='ZR')
        self.outlines(0, 1, 'R', 'ZR')
        # two shoulder callouts of one number shown: the outline is not one callout's
        self.vote(1, 'N_Guide2L_00', console='ZR', grip='ZR', pro='ZR')
        self.vote(1, 'N_Guide2L_01', console='R', grip='R', pro='R')
        self.outlines(1, 2, 'ZR')
        # a callout that is not on a shoulder
        self.vote(2, 'N_Guide1L_00', console='A', grip='A', pro='A')
        self.outlines(2, 1, 'ZR')
        # an outline of another callout number
        self.vote(3, 'N_Guide1L_00', console='ZR', grip='ZR', pro='ZR')
        self.outlines(3, 2, 'R')
        out = self.pointed()
        self.assertEqual(out[(0, 'N_Guide1L_00')], 'ZR')
        self.assertEqual((out[(1, 'N_Guide2L_00')], out[(1, 'N_Guide2L_01')]), ('ZR', 'R'))
        self.assertEqual(out[(2, 'N_Guide1L_00')], 'A')
        self.assertEqual(out[(3, 'N_Guide1L_00')], 'ZR')


if __name__ == '__main__':
    unittest.main()
