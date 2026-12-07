#pragma once

// Whole-sentence lattice association options. Disabled by default.
struct SentenceAssociationOptions
{
    bool word_lattice = false;           // kenlm word-lattice whole-sentence candidate (CandidateSource::Generated)
    bool show_next_on_duplicate = false; // show next distinct lattice candidate when top-1 duplicates

    bool any_sentence_source() const
    {
        return word_lattice;
    }

    bool operator==(const SentenceAssociationOptions &other) const
    {
        return word_lattice == other.word_lattice && show_next_on_duplicate == other.show_next_on_duplicate;
    }
    bool operator!=(const SentenceAssociationOptions &other) const
    {
        return !(*this == other);
    }
};
