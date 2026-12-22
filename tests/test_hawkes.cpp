// Hawkes process: likelihood against the textbook double sum, recovery of known parameters, residuals.
#include "check.hpp"
#include "hawkes.hpp"
#include "stats.hpp"

const Hawkes kTrue{0.5, 0.4, 0.2, 2.0};                   // the handbook's example: alpha 1.2, beta 2

void fast_likelihood_equals_the_double_sum() {
    Random rng(1);
    const auto x = simulate(kTrue, 0, 200, rng);
    double slow = 0;
    for (std::size_t i = 0; i < x.size(); ++i) {
        double rate = kTrue.mu;
        for (std::size_t j = 0; j < i; ++j) rate += kTrue.branching() * kTrue.beta * std::exp(-kTrue.beta * (x[i].t - x[j].t));
        slow += std::log(rate) - kTrue.branching() * (1 - std::exp(-kTrue.beta * (x.back().t - x[i].t)));
    }
    slow -= kTrue.mu * x.back().t;
    CHECK(x.size() > 100 && std::abs(slow - log_likelihood(kTrue, x, 0)) < 1e-6);
}
void event_count_matches_theory() {
    Random rng(2);
    const auto x = simulate(kTrue, 0, 40000, rng);
    CHECK(std::abs((double)x.size() / 40000 / kTrue.mean_rate() - 1) < 0.03);
}
void fit_recovers_known_parameters_within_10_percent() {
    Random rng(3);
    const auto x = simulate(kTrue, 0, 20000, rng);
    const Hawkes h = fit(x, 0);
    std::printf("  true mu %.2f self %.2f cross %.2f beta %.2f | fitted %.3f %.3f %.3f %.3f (%zu events)\n", kTrue.mu,
                kTrue.self, kTrue.cross, kTrue.beta, h.mu, h.self, h.cross, h.beta, x.size());
    CHECK(std::abs(h.mu / kTrue.mu - 1) < 0.1 && std::abs(h.beta / kTrue.beta - 1) < 0.1);
    CHECK(std::abs(h.self / kTrue.self - 1) < 0.1 && std::abs(h.cross / kTrue.cross - 1) < 0.1);
}
void residuals_accept_the_right_model_and_reject_poisson() {
    Random rng(4);
    const auto x = simulate(kTrue, 0, 5000, rng);
    CHECK(ks_exponential(residuals(kTrue, x, 0)).p_value > 0.01);
    CHECK(ks_exponential(residuals(Hawkes{kTrue.mean_rate(), 0, 0, 1}, x, 0)).p_value < 1e-6);
}
void minimiser_finds_a_curved_valley() {
    const Point p = minimise([](const Point& x) {
        return 100 * std::pow(x[1] - x[0] * x[0], 2) + std::pow(1 - x[0], 2); }, {-1.2, 1.0});
    CHECK(std::abs(p[0] - 1) < 1e-3 && std::abs(p[1] - 1) < 1e-3);
}
int main() {
#define T(t) run(#t, t)
    T(fast_likelihood_equals_the_double_sum); T(event_count_matches_theory);
    T(fit_recovers_known_parameters_within_10_percent); T(residuals_accept_the_right_model_and_reject_poisson);
    T(minimiser_finds_a_curved_valley);
    return g_failures != 0;
}
