// Match lceda-connect's subject policy, including its Han character range.
function checkSubject({ subject = "" }) {
  if (!/[一-龥]/u.test(subject)) return [false, "简述至少包含一个汉字"];
  if ([...subject].length > 50) return [false, "简述最多 50 个字符"];
  if (/[.。．;；]$/u.test(subject)) return [false, "简述不能以句号或分号结尾"];
  return [true];
}

export default {
  extends: ["@commitlint/config-conventional"],
  plugins: [{ rules: { "chinese-subject": checkSubject } }],
  rules: {
    "subject-case": [0],
    "chinese-subject": [2, "always"],
  },
};
