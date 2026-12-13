/*!
 * @file
 * @brief bigint division methods.
 */

#include <stdio.h>   // fprintf
#include <string.h>  // memcpy

#include "_bi_internals.h"
#include "Bigint.h"

static bool check_division_by_0(const Bigint *const n2) _nonnull;
static bool quotient_is_less_than_1(
	const Bigint *const restrict n1, const Bigint *const restrict n2
) _nonnull;
static Bigint *get_remainder(
	const Bigint *const restrict n1, const Bigint *const restrict n2,
	Bigint *const restrict quotient
) _nonnull;
static ldigit_ty get_current_quotient(
	Bigint *const restrict slice, const Bigint *const restrict n2,
	Bigint *restrict *const restrict rem
);
static len_ty drop_next(
	Bigint *const restrict slice, const Bigint *const restrict rem,
	const Bigint *const restrict n1, len_ty n1_i,
	const Bigint *const restrict n2
) _nonnull_pos(1, 3, 5);
static bi_divmod_res divide(
	const Bigint *const restrict n1, const Bigint *const restrict n2
) _nonnull;
static bi_divmod_res divide_negatives(
	Bigint *const restrict n1, Bigint *const restrict n2
) _nonnull;

/*!
 * @brief check if the denominator is zero.
 * @private @memberof bigint
 *
 * @param[in] n2 denominator.
 *
 * @return 1 if n2 is zero, else 0.
 */
static bool check_division_by_0(const Bigint *const n2)
{
	if (n2->len < 1 || (n2->len == 1 && !n2->num[0]))
	{
		fprintf(stderr, "Error: division by zero.\n");
		return (true);
	}

	return (false);
}

/*!
 * @brief check if numerator < denominator.
 * @private @memberof bigint
 *
 * @param[in] n1 numerator/divisor.
 * @param[in] n2 denominator/dividend.
 *
 * @return true if numerator < denominator, false if not.
 */
static bool quotient_is_less_than_1(
	const Bigint *const restrict n1, const Bigint *const restrict n2
)
{
	return (_bi_compare_const(n1, n2) < 0);
}

/*!
 * @brief calculate remainder.
 * @private @memberof bigint
 *
 * ```C
 * remainder = dividend - (divisor * quotient)
 * ```
 *
 * @param[in] n1 the dividend.
 * @param[in] n2 the divisor.
 * @param[in] quotient current quotient.
 *
 * @return pointer to the remainder on success, NULL on failure.
 */
static Bigint *get_remainder(
	const Bigint *const restrict n1, const Bigint *const restrict n2,
	Bigint *const restrict quotient
)
{
	Bigint num1 = *n1, num2 = *n2;
	Bigint *const restrict multiple = bi_multiply(&num2, quotient);

	if (!multiple)
		return (NULL);

	Bigint *const restrict remainder = bi_subtract(&num1, multiple);

	_bi_free(multiple);
	return (remainder);
}

/*!
 * @brief calculate a single "digit" of the quotient.
 * @private @memberof bigint
 *
 * @param[in] slice the current "slice" of the bigint being divided.
 * @param[in] n2 the denominator.
 * @param[out] rem address of a `bigint` pointer to store the remainder.
 *
 * @return an int representing a "digit" of the quotient, -1 on error.
 */
static ldigit_ty get_current_quotient(
	Bigint *const restrict slice, const Bigint *const restrict n2,
	Bigint *restrict *const restrict rem
)
{
	Bigint q_estimate = {
		.len = 1, .is_negative = false, .num = (udigit_ty[2]){0}
	};
	uldigit_ty msd_slice = slice->num[slice->len - 1];

	if (slice->len > n2->len)
		msd_slice = (msd_slice * BIGINT_BASE) + slice->num[slice->len - 2];

	// quotient ≈ most significant "digit" (m.s.d) of slice / m.s.d of denominator.
	uldigit_ty q_est = msd_slice / n2->num[n2->len - 1];
	if (q_est >= BIGINT_BASE)
		q_est = BIGINT_BASE - 1;
	q_estimate.num[0] = (udigit_ty)q_est;
	*rem = _bi_free(*rem);
	*rem = get_remainder(slice, n2, &q_estimate);
	if (!(*rem))
		return (-1);

	/**
	 * The remainder is calculated as:
	 * remainder = (slice - (q_estimate * denominator))
	 * To get the correct quotient the following condition must be satisfied:
	 * 0 <= remainder < denominator
	 */
	while ((*rem)->is_negative || _bi_compare_const(*rem, n2) >= 0)
	{
		const uldigit_ty denom_msd = (uldigit_ty)n2->num[n2->len - 1] + 1U;
		uldigit_ty rem_msd = (*rem)->num[(*rem)->len - 1];

		if ((*rem)->len > n2->len)
			rem_msd = (rem_msd * BIGINT_BASE) + (*rem)->num[(*rem)->len - 2];

		if ((*rem)->is_negative)  // quotient estimate was too big.
		{
			uldigit_ty over_shoot = rem_msd / denom_msd;

			if (over_shoot == 0)
				over_shoot = 1;

			if (over_shoot > q_estimate.num[0])
				over_shoot = q_estimate.num[0];

			bi_isubtract_int(&q_estimate, (intmax_t)over_shoot);
		}
		else  // quotient estimate was too small.
		{
			uldigit_ty under_shoot = rem_msd / denom_msd;

			if (under_shoot == 0)
				under_shoot = 1;

			bi_iadd_int(&q_estimate, (intmax_t)under_shoot);
		}

		*rem = _bi_free(*rem);
		*rem = get_remainder(slice, n2, &q_estimate);
		if (!(*rem))
			return (-1);
	}

	return (q_estimate.num[0]);
}

/*!
 * @brief drop in the next "digits" from numerator into slice.
 * @private @memberof bigint
 *
 * @param[out] slice holder for "digits" to be dropped.
 * @param[in] rem remainder from previous division step.
 * @param[in] n1 numerator/dividend.
 * @param[in] n1_i index of the next "digit" to be dropped.
 * @param[in] n2 denominator/divisor.
 *
 * @return number of "digits" dropped from n1.
 */
static len_ty drop_next(
	Bigint *const restrict slice, const Bigint *const restrict rem,
	const Bigint *const restrict n1, len_ty n1_i,
	const Bigint *const restrict n2
)
{
	len_ty due_digits = n2->len;
	const len_ty offset = 1;

	if (rem)  // Copy "digits" from remainder into slice.
	{
		memcpy(
			&slice->num[slice->len - rem->len], rem->num,
			sizeof(*rem->num) * rem->len
		);
		due_digits = n2->len - rem->len;
	}
	// If !remainder then; n2.len "digits" will be dropped from `n1`.

	// Drop in as many "digits" as possible from `n1`.
	// n1_i should not wrap.
	// calling function must also detect this condition.
	if (due_digits > (n1_i + 1))
	{
		const len_ty new_offset = offset + due_digits - (n1_i + 1);
		due_digits = n1_i + 1;
		memcpy(
			&slice->num[new_offset], &n1->num[0], sizeof(*n1->num) * due_digits
		);
		return (due_digits);
	}

	// Drop in "digits" from `n1` until `due_digits` == 0.
	if (due_digits > 0)
	{
		n1_i -= due_digits - 1;  // n1_i is already included.
		memcpy(
			&slice->num[offset], &n1->num[n1_i], sizeof(*n1->num) * due_digits
		);
		// `n1_i` should point to the index of the next "digit" to drop.
		n1_i--;
	}

	if (_cmp_rev_uint_arr(&slice->num[offset], n2->num, n2->len) < 0)
	{  // If slice < n2 then; drop an extra "digit".
		slice->num[0] = n1->num[n1_i];
		due_digits++;
	}

	return (due_digits);
}

/*!
 * @brief divide two bigints.
 * @private @memberof bigint
 *
 * @param n1 numerator/divisor.
 * @param n2 denominator/dividend.
 *
 * @return a struct with pointers to the results,
 * struct with NULL pointers on error.
 */
static bi_divmod_res
divide(const Bigint *const restrict n1, const Bigint *const restrict n2)
{
	len_ty slice_offset = 1, q_i = 0, n1_i = 0, dropped = 0;
	ldigit_ty current_q = 0;
	bi_divmod_res res = {0};

	/* Since division is reverse of multiplication then; */
	/* quotient "digits" = numerator "digits" - denominator "digits" + */
	/* (0 or 1). */
	if (n1->num[n1->len - 1] < n2->num[n2->len - 1])
		res.quotient = _bi_alloc((n1->len == n2->len ? 1 : n1->len - n2->len));
	else
		res.quotient = _bi_alloc(n1->len - n2->len + 1);

	/* len_slice = len of n2, +1 for an extra dropdown. */
	Bigint *current_slice = _bi_alloc(n2->len + 1);

	if (!current_slice || !res.quotient)
		goto error_cleanup;

	n1_i = n1->len - 1;
	dropped = drop_next(current_slice, NULL, n1, n1_i, n2);
	if (n1_i < dropped)
		n1_i = 0;
	else  // `n1_i` should point to the index of the next "digit" to drop.
		n1_i -= dropped;

	slice_offset = current_slice->len - dropped;
	q_i = res.quotient->len;
	while (q_i > 0)
	{
		q_i--;
		current_q = get_current_quotient(
			&(Bigint){.is_negative = current_slice->is_negative,
					  .len = current_slice->len - slice_offset,
					  .num = current_slice->num + slice_offset},
			n2, &(res.remainder)
		);
		if (current_q < 0)
			goto error_cleanup;

		res.quotient->num[q_i] = current_q;
		dropped = drop_next(current_slice, res.remainder, n1, n1_i, n2);
		if (n1_i < dropped)
			n1_i = 0;
		else
			n1_i -= dropped;

		if (dropped > 0)
		{
			slice_offset = current_slice->len - (dropped + res.remainder->len);
			// One drop is discounted after every division.
			q_i -= --dropped;
			// For every "digit" dropped into `current_slice` set quotient[i] to 0.
			memset(
				&(res.quotient->num[q_i]), 0,
				sizeof(*(res.quotient->num)) * dropped
			);
		}
	}

	if (q_i > 0)
	{
error_cleanup:
		res.quotient = _bi_free(res.quotient);
		res.remainder = _bi_free(res.remainder);
	}

	current_slice = _bi_free(current_slice);
	_bi_trim(res.quotient);
	_bi_trim(res.remainder);
	return (res);
}

/*!
 * @brief handle division of two signed bigints.
 * @private @memberof bigint
 *
 * @param[in] n1 numerator/divisor.
 * @param[in] n2 denominator/dividend.
 *
 * @return a struct with pointers to the results,
 * struct with NULL pointers on error.
 */
static bi_divmod_res
divide_negatives(Bigint *const restrict n1, Bigint *const restrict n2)
{
	const bool neg1 = n1->is_negative, neg2 = n2->is_negative;
	bi_divmod_res res = {0};

	n1->is_negative = false;
	n2->is_negative = false;
	res = bi_divmod(n1, n2);
	if (!res.quotient || !res.remainder)
		goto cleanup;

	if (neg1 && neg2)  // -8 / -5 = 8 / 5
		goto cleanup;

	if (neg1 != neg2)
	{
		if (!bi_iszero(res.remainder))
		{
			// -7 / 4 = -((7 / 4) + 1)
			Bigint one = {
				.len = 1, .is_negative = false, .num = (udigit_ty[1]){1}
			};

			res.quotient = _bi_resize(res.quotient, res.quotient->len + 1);
			if (!res.quotient)
			{
				res.remainder = _bi_free(res.remainder);
				goto cleanup;
			}

			bi_iadd(res.quotient, &one);
		}

		if (!bi_iszero(res.quotient))
			res.quotient->is_negative = true;
	}

cleanup:
	n1->is_negative = neg1;
	n2->is_negative = neg2;
	_bi_trim(res.quotient);
	_bi_trim(res.remainder);
	return (res);
}

/*!
 * @brief handle division of two bigints, returning both quotient and
 * remainder.
 * @public @memberof bigint
 *
 * @param[in] n1 numerator/divisor.
 * @param[in] n2 denominator/dividend.
 *
 * @return a struct with pointers to the quotient and remainder,
 * a struct with NULL pointers on error.
 */
bi_divmod_res bi_divmod(Bigint *const restrict n1, Bigint *const restrict n2)
{
	bi_divmod_res res = {0};

	if ((!n1 || !n2) || (n1->len < 0 || n2->len < 0))
		return (res);

	if (bi_isNaN(_bi_trim(n1)) || bi_isNaN(_bi_trim(n2)))
	{
		res.quotient = _bi_alloc(0);
		res.remainder = _bi_alloc(0);
		return (res);
	}

	if (check_division_by_0(n2))
		return (res);

	if (n1->is_negative || n2->is_negative)
		res = divide_negatives(n1, n2);
	else
	{
		if (bi_iszero(n1))  // then quotient and remainder == 0
		{
			res.quotient = _bi_alloc(1);
			res.remainder = _bi_alloc(1);
			if (!res.quotient || !res.remainder)
				goto error_cleanup;

			return (res);
		}
		else if (quotient_is_less_than_1(n1, n2))  // then remainder == n1
		{
			res.quotient = _bi_alloc(1);
			res.remainder = _bi_alloc(n1->len);
			if (!res.quotient || !res.remainder)
				goto error_cleanup;

			memcpy(res.remainder->num, n1->num, sizeof(*n1->num) * n1->len);
			return (res);
		}

		res = divide(n1, n2);
	}

	if (!res.quotient || !res.remainder)
	{
error_cleanup:
		res.quotient = _bi_free(res.quotient);
		res.remainder = _bi_free(res.remainder);
		return (res);
	}

	if (res.quotient->is_negative && !bi_iszero(res.remainder))
	{
		// for case: -7 / 4 == -2 or 7 / -4 == -2 then;
		// 	-7 % 4 = 1 and 7 % -4 = -1
		const bool neg2 = n2->is_negative;
		Bigint *const restrict old_rem = res.remainder;

		n2->is_negative = false;
		res.remainder = bi_subtract(n2, old_rem);
		n2->is_negative = neg2;
		_bi_free(old_rem);
	}

	if (!bi_iszero(res.remainder))
		res.remainder->is_negative = n2->is_negative;
	_bi_trim(res.quotient);
	_bi_trim(res.remainder);
	return (res);
}

/*!
 * @brief handle division of two bigints.
 * @public @memberof bigint
 *
 * @param[in] n1 numerator.
 * @param[in] n2 denominator.
 *
 * @return pointer to the result, NULL on failure.
 */
Bigint *bi_divide(Bigint *const restrict n1, Bigint *const restrict n2)
{
	if ((!n1 || !n2) || (n1->len < 0 || n2->len < 0))
		return (NULL);

	bi_divmod_res result = bi_divmod(n1, n2);

	result.remainder = _bi_free(result.remainder);
	_bi_trim(result.quotient);
	return (result.quotient);
}

/*!
 * @brief handle modulo of two bigints.
 * @public @memberof bigint
 *
 * @param[in] n1 numerator.
 * @param[in] n2 denominator.
 *
 * @return pointer to the result, NULL on failure.
 */
Bigint *bi_modulo(Bigint *const restrict n1, Bigint *const restrict n2)
{
	if ((!n1 || !n2) || (n1->len < 0 || n2->len < 0))
		return (NULL);

	bi_divmod_res result = bi_divmod(n1, n2);

	result.quotient = _bi_free(result.quotient);
	_bi_trim(result.remainder);
	return (result.remainder);
}
