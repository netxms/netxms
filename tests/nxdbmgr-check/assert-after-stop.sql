/* State after the check stopped at first error found. IDs 401-499. */

/* 401: database is not left locked */
INSERT INTO nxdbmgr_check_assert (id) SELECT CASE WHEN (SELECT count(*) FROM config WHERE var_name='DBLockStatus' AND var_value='UNLOCKED')=1 THEN 401 ELSE 0 END FROM nxdbmgr_check_assert WHERE id=0;

/* 402: nothing was fixed, threshold for non-existing DCI is still there */
INSERT INTO nxdbmgr_check_assert (id) SELECT CASE WHEN (SELECT count(*) FROM thresholds WHERE threshold_id=999001)=1 THEN 402 ELSE 0 END FROM nxdbmgr_check_assert WHERE id=0;
