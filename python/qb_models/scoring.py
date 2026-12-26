"""Macro F1 and its error bar."""
import numpy as np


def confusion(truth: np.ndarray, guess: np.ndarray, classes: int = 3) -> np.ndarray:
    """Counts, one row per true class and one column per guessed class."""
    return np.bincount(truth * classes + guess, minlength=classes * classes).reshape(classes, classes)


def macro_f1(counts: np.ndarray) -> np.ndarray:
    """F1 of each class, averaged, times 100. F1 is 2 * hits / (times guessed + times true).

    `counts` may have extra axes in front. A class that is never true and never guessed scores 0.
    """
    hits = np.diagonal(counts, axis1=-2, axis2=-1)
    total = counts.sum(-1) + counts.sum(-2)
    return 100 * (2 * hits / np.maximum(total, 1)).mean(-1)


def f1_error(truth: np.ndarray, guess: np.ndarray, block: int = 1000, rounds: int = 1000, seed: int = 1) -> float:
    """Half of a 95% interval, from drawing whole blocks of neighbours again and again.

    Neighbouring windows share most of their rows, so treating them as independent
    would make the interval far too small. It does not cover retraining with another seed.
    """
    edges = range(0, len(truth), block)
    parts = np.stack([confusion(truth[i:i + block], guess[i:i + block]) for i in edges])
    rng = np.random.default_rng(seed)
    times = rng.multinomial(len(parts), np.full(len(parts), 1 / len(parts)), size=rounds)
    scores = macro_f1(np.einsum("rb,bij->rij", times, parts))
    low, high = np.percentile(scores, [2.5, 97.5])
    return float((high - low) / 2)
